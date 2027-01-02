#include "engine/load_cel.hpp"
#include "cursor.h"
#include "panels/quest_log.hpp"
#include "quests.h"
#include "qol/stash.h"
#include "qol/visual_store.h"
#include "engine/render/text_render.hpp"
#include "engine/render/clx_render.hpp"
#include "control/control.hpp"
#include "panels/ui_panels.hpp"
#include "cursor.h"
#include "inv.h"
#include "survival.h"

#include <algorithm>
#include <string>
#include "utils/language.h"
#include "control/control_chat.hpp"
#include "engine/random.hpp"
#include "cursor.h"
#include "inv.h"
#include "stores.h"
#include "items.h"
#include "missiles.h"
#include "monster.h"
#include "player.h"
#include "spells.h"

namespace devilution {

SurvivalSession gSurvival;

namespace {

constexpr int kTicksPerSecond = 20;
constexpr int kPrepDurationTicks = 25 * kTicksPerSecond;
constexpr int kSurgeIntervalTicks = 12 * kTicksPerSecond;
constexpr int kSafeMonsterCap = 165;

int CountActivePlayers()
{
	int count = 0;
	for (const auto &player : Players) {
		if (player.plractive && player._pHitPoints > 0) {
			count++;
		}
	}
	return std::max(1, count);
}

int CountAliveMonsters()
{
	int alive = 0;
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		int mi = ActiveMonsters[i];
		if (mi < MAX_PLRS || Monsters[mi].ai == MonsterAIID::Golem) {
			continue;
		}
		if (Monsters[mi].hitPoints > Fixed26_6::fromInt(0)) {
			alive++;
		}
	}
	return alive;
}

int GetLoadedMonsterTypeCount()
{
	int count = 0;
	while (count < static_cast<int>(MaxLvlMTypes) && LevelMonsterTypes[count].type != MT_INVALID) {
		count++;
	}
	return count;
}

Point PickPerimeterSpawnTile(Point center, int radius)
{
	for (int attempt = 0; attempt < 25; attempt++) {
		int dx = -radius + GenerateRnd(radius * 2 + 1);
		int dy = -radius + GenerateRnd(radius * 2 + 1);
		if (std::abs(dx) < radius / 2 && std::abs(dy) < radius / 2) {
			dx = (dx >= 0) ? radius : -radius;
		}
		Point candidate = { center.x + dx, center.y + dy };
		if (InDungeonBounds(candidate) && dPiece[candidate.x][candidate.y] != 0
		    && !TileHasAny(candidate, TileProperties::Solid)
		    && dMonster[candidate.x][candidate.y] == 0 && dPlayer[candidate.x][candidate.y] == 0) {
			return candidate;
		}
	}
	return center;
}

size_t PickWaveMonsterTypeIndex(int wave)
{
	int typeCount = GetLoadedMonsterTypeCount();
	if (typeCount <= 0)
		return 0;
	int maxIdx = std::min<int>(typeCount - 1, 1 + (wave / 2));
	for (int attempt = 0; attempt < 16; attempt++) {
		size_t idx = static_cast<size_t>(GenerateRnd(maxIdx + 1));
		if (LevelMonsterTypes[idx].data().ai != MonsterAIID::Golem) {
			return idx;
		}
	}
	for (int i = 0; i < typeCount; i++) {
		if (LevelMonsterTypes[i].data().ai != MonsterAIID::Golem) {
			return static_cast<size_t>(i);
		}
	}
	return 0;
}

void SpawnHordeSurge(int wave, bool spawnBoss)
{
	if (GetLoadedMonsterTypeCount() <= 0)
		return;
	int playerCount = CountActivePlayers();
	int surgeCount = std::min(32, (8 + wave * 2) * playerCount);
	float hpScale = 1.0f + (wave - 1) * 0.10f;
	float dmgScale = 1.0f + (wave - 1) * 0.05f;

	for (int i = 0; i < surgeCount; i++) {
		if (CountAliveMonsters() >= kSafeMonsterCap) {
			break;
		}
		Point pos = PickPerimeterSpawnTile(gSurvival.arenaCenter, 14);
		size_t typeIdx = PickWaveMonsterTypeIndex(wave);
		Monster *mon = AddMonster(pos, Direction::South, typeIdx, true);
		if (mon != nullptr) {
			int baseHp = std::max<int>(10, mon->maxHitPoints.whole());
			mon->maxHitPoints = Fixed26_6::fromInt(static_cast<int>(baseHp * hpScale));
			mon->hitPoints = mon->maxHitPoints;
			mon->minDamage = static_cast<uint8_t>(std::min(250, static_cast<int>(mon->minDamage * dmgScale) + 1));
			mon->maxDamage = static_cast<uint8_t>(std::min(255, static_cast<int>(mon->maxDamage * dmgScale) + 2));
			mon->goal = MonsterGoal::Attack;
			mon->enemy = static_cast<uint8_t>(MyPlayerId);
			mon->enemyPosition = Players[MyPlayerId].position.tile;
			mon->flags &= ~MFLAG_NO_ENEMY;
			mon->activeForTicks = 255;
		}
	}

	if (spawnBoss && CountAliveMonsters() < static_cast<int>(MaxMonsters) - 1) {
		Point bossPos = PickPerimeterSpawnTile(gSurvival.arenaCenter, 12);
		int typeCount = GetLoadedMonsterTypeCount();
		size_t bossTypeIdx = (typeCount > 0) ? static_cast<size_t>(typeCount - 1) : 0;
		Monster *boss = AddMonster(bossPos, Direction::South, bossTypeIdx, true);
		if (boss != nullptr) {
			int baseHp = std::max<int>(50, boss->maxHitPoints.whole());
			boss->maxHitPoints = Fixed26_6::fromInt(static_cast<int>(baseHp * hpScale * 3.0f));
			boss->hitPoints = boss->maxHitPoints;
			boss->uniqueType = UniqueMonsterType::Garbud;
		}
	}
}

void SpawnEndOfRoundRelicFountain(int wave)
{
	int players = CountActivePlayers();
	for (int p = 0; p < players; p++) {
		Point dropPos = { gSurvival.arenaCenter.x + (p - 1), gSurvival.arenaCenter.y + 2 };
		SpawnRewardItem(IDI_GOLD, dropPos, true);
		if (Monsters[0].hitPoints.whole() >= 0) {
			SpawnItem(Monsters[0], dropPos, true, true);
		}
	}
	int potionCount = players * 3;
	for (int i = 0; i < potionCount; i++) {
		Point potPos = { gSurvival.arenaCenter.x - 2 + (i % 5), gSurvival.arenaCenter.y - 2 - (i / 5) };
		SpawnRewardItem((i % 2 == 0) ? IDI_HEAL : IDI_MANA, potPos, true);
	}
}

} // namespace

void GiveSurvivalStarterKit(Player &player)
{
	bool hasWarScroll = false;
	bool hasAnvil = false;
	for (int i = 0; i < player._pNumInv; i++) {
		if (player.InvList[i].IDidx == IDI_MAPOFDOOM)
			hasWarScroll = true;
		if (player.InvList[i].IDidx == IDI_FUNGALTM)
			hasAnvil = true;
	}
	if (!hasWarScroll || !hasAnvil) {
		InitCursor();
		if (!hasWarScroll) {
			Item scroll {};
			InitializeItem(scroll, IDI_MAPOFDOOM);
			scroll._iIdentified = true;
			AutoPlaceItemInInventory(player, scroll, false);
		}
		if (!hasAnvil) {
			Item anvil {};
			InitializeItem(anvil, IDI_FUNGALTM);
			anvil._iIdentified = true;
			AutoPlaceItemInInventory(player, anvil, false);
		}
		FreeCursor();
	}
}

void EnsureSurvivalStarterKit(int playerId)
{
	if (playerId < 0 || playerId >= MAX_PLRS)
		return;
	Player &player = Players[playerId];
	if (!player.plractive)
		return;
	GiveSurvivalStarterKit(player);
}

void ActivateEndlessWarScroll(int playerId)
{
	if (playerId < 0 || playerId >= MAX_PLRS)
		return;
	Player &player = Players[playerId];
	Point center = player.position.tile;
	if (setlevel && setlvlnum == SL_BONECHAMB)
		center = { 70, 40 };
	if (!gSurvival.enabled || gSurvival.state == SurvivalState::Inactive || gSurvival.state == SurvivalState::GameOver) {
		gSurvival.enabled = true;
		gSurvival.currentWave = 0;
		gSurvival.arenaCenter = center;
		gSurvival.state = SurvivalState::PrepPhase;
		gSurvival.stateTimerTicks = 3 * kTicksPerSecond;
		EnsureSurvivalStarterKit(playerId);
	} else if (gSurvival.state == SurvivalState::PrepPhase) {
		gSurvival.arenaCenter = center;
		gSurvival.stateTimerTicks = 1; // Skip remaining prep timer immediately
	}
}

static void UpdateMercSkills(Player &player);

void ProcessSurvivalTick()
{
	if (gSurvival.godMode) {
		for (auto &player : Players) {
			if (player.plractive) {
				player._pInvincible = false;
				player._pHitPoints = player._pMaxHP;
				player._pHPBase = player._pMaxHPBase;
				player._pMana = player._pMaxMana;
				player._pManaBase = player._pMaxManaBase;
			}
		}
	}
	if (MyPlayer != nullptr && gSurvival.merc.type != MercType::None && gSurvival.merc.alive) {
		SpawnMercForPlayer(*MyPlayer);
	}
	if (!gSurvival.enabled || gSurvival.state == SurvivalState::Inactive || gSurvival.state == SurvivalState::GameOver) {
		return;
	}
	if (leveltype == DTYPE_TOWN) {
		return; // Wait until player enters the Survival Arena portal
	}
	if (setlevel && setlvlnum == SL_BONECHAMB) {
		gSurvival.arenaCenter = { 70, 40 };
	}

	bool anyAlive = false;
	for (const auto &player : Players) {
		if (player.plractive && player._pHitPoints > 0) {
			anyAlive = true;
			break;
		}
	}
	if (!anyAlive) {
		gSurvival.state = SurvivalState::GameOver;
		return;
	}

	switch (gSurvival.state) {
	case SurvivalState::PrepPhase:
		if (--gSurvival.stateTimerTicks <= 0) {
			gSurvival.currentWave++;
			gSurvival.surgesRemaining = 3 + (gSurvival.currentWave / 5);
			gSurvival.surgeCooldownTicks = 0;
			gSurvival.state = SurvivalState::SpawningWave;
		}
		break;

	case SurvivalState::SpawningWave:
		if (--gSurvival.surgeCooldownTicks <= 0) {
			bool isFinalSurge = (gSurvival.surgesRemaining == 1);
			bool isBossWave = (gSurvival.currentWave % 5 == 0) && isFinalSurge;
			SpawnHordeSurge(gSurvival.currentWave, isBossWave);

			gSurvival.surgesRemaining--;
			gSurvival.surgeCooldownTicks = kSurgeIntervalTicks;

			if (gSurvival.surgesRemaining <= 0) {
				gSurvival.state = SurvivalState::InCombat;
			}
		}
		gSurvival.monstersRemaining = CountAliveMonsters();
		break;

	case SurvivalState::InCombat:
		gSurvival.monstersRemaining = CountAliveMonsters();
		if (gSurvival.monstersRemaining == 0) {
			for (auto &player : Players) {
				if (player.plractive) {
					int waveBonus = 50 + (gSurvival.currentWave * 25);
					player.soulEssence += waveBonus;
					player.survivalScore += waveBonus * 10;
				}
			}
			SpawnEndOfRoundRelicFountain(gSurvival.currentWave);
			gSurvival.state = SurvivalState::PrepPhase;
			gSurvival.stateTimerTicks = kPrepDurationTicks;
		}
		break;

	default:
		break;
	}
	if (MyPlayer != nullptr) {
		UpdateMercSkills(*MyPlayer);
	}
}

void OnSurvivalMonsterKilled(int monsterIndex, int killerPlayerId)
{
	if (!gSurvival.enabled || killerPlayerId < 0 || killerPlayerId >= MAX_PLRS) {
		return;
	}
	if (monsterIndex < MAX_PLRS || monsterIndex >= static_cast<int>(MaxMonsters) || Monsters[monsterIndex].ai == MonsterAIID::Golem) {
		return;
	}

	Player &killer = Players[killerPlayerId];
	int essenceGain = 8 + (gSurvival.currentWave * 3);
	killer.soulEssence += essenceGain;
	killer.survivalScore += essenceGain * 5;

	if (Monsters[monsterIndex].uniqueType != UniqueMonsterType::None) {
		killer.bossEssence += 1;
		killer.survivalScore += 1000 * gSurvival.currentWave;
		CreateRndItem(Monsters[monsterIndex].position.tile, true, true, false);
	}
}

void TriggerChaoticCorruptionProc(int playerId, CorruptionType type, bool isSpellCast)
{
	if (playerId < 0 || playerId >= MAX_PLRS) {
		return;
	}
	Player &player = Players[playerId];
	Point pos = player.position.tile;

	switch (type) {
	case CorruptionType::UnstableRift:
		if (GenerateRnd(100) < 10 && CountAliveMonsters() < static_cast<int>(MaxMonsters) - 1) {
			AddMonster({ pos.x + 1, pos.y + 1 }, Direction::South, PickWaveMonsterTypeIndex(gSurvival.currentWave), true);
		}
		break;

	case CorruptionType::BloodPact:
		if (GenerateRnd(100) < 15) {
			Fixed26_6 hpDrain = std::max(Fixed26_6::fromInt(1), player._pHitPoints / 20);
			player._pHitPoints = std::max(Fixed26_6::fromInt(1), player._pHitPoints - hpDrain);
			AddMissile(pos, pos, Direction::South, MissileID::Nova, TARGET_MONSTERS, playerId, 0, 12);
		}
		break;

	case CorruptionType::ManaVolatility:
		if (isSpellCast && GenerateRnd(100) < 15) {
			player._pMana = std::max(Fixed26_6::fromInt(0), player._pMana - (player._pMaxMana / 10));
			AddMissile(pos, pos, Direction::South, MissileID::Nova, TARGET_BOTH, playerId, 0, 15);
		}
		break;

	case CorruptionType::CursedGravity:
		if (GenerateRnd(100) < 10) {
			for (size_t i = 0; i < ActiveMonsterCount; i++) {
				int mi = ActiveMonsters[i];
				if (Monsters[mi].position.tile.WalkingDistance(pos) <= 6) {
					Monsters[mi].position.tile = pos;
				}
			}
		}
		break;

	default:
		break;
	}
}

void CheckPlayerCorruptionProcs(int playerId, bool isSpellCast)
{
	if (playerId < 0 || playerId >= MAX_PLRS)
		return;
	Player &player = Players[playerId];
	for (const Item &equipped : player.InvBody) {
		if (!equipped.isEmpty() && equipped._iCorruption != CorruptionType::None) {
			TriggerChaoticCorruptionProc(playerId, equipped._iCorruption, isSpellCast);
		}
	}
}

int GetForgeEssenceCost(const Item &item)
{
	return 40 + (item._iTemperLevel * 35);
}

int GetRerollEssenceCost(const Item &item)
{
	return 60 + (gSurvival.currentWave * 10);
}

bool ForgeOrOverchargeItem(int playerId, Item &item, std::string &outMessage)
{
	if (playerId < 0 || playerId >= MAX_PLRS || item.isEmpty())
		return false;
	Player &player = Players[playerId];
	if (item._iSoulboundOwner != -1 && item._iSoulboundOwner != playerId) {
		outMessage = "Bound to another hero!";
		return false;
	}
	if (item._iTemperLevel >= 10) {
		outMessage = "Max Temper (+10) reached!";
		return false;
	}
	int cost = GetForgeEssenceCost(item);
	if (player.soulEssence < cost) {
		outMessage = "Need " + std::to_string(cost) + " Soul Essence!";
		return false;
	}

	player.soulEssence -= cost;
	item._iSoulboundOwner = static_cast<int8_t>(playerId);
	item._iTemperLevel++;

	if (item._iMaxDam > 0) {
		item._iMinDam = static_cast<uint8_t>(std::min(250, item._iMinDam + 2 + (item._iTemperLevel / 2)));
		item._iMaxDam = static_cast<uint8_t>(std::min(255, item._iMaxDam + 3 + (item._iTemperLevel / 2)));
	}
	if (item._iAC > 0) {
		item._iAC = static_cast<int16_t>(item._iAC + 4 + item._iTemperLevel);
	}
	item._iPLDam += 8;

	// +6 and above: 35% chance of Chaotic Corruption
	if (item._iTemperLevel >= 6 && item._iCorruption == CorruptionType::None && GenerateRnd(100) < 35) {
		int roll = 1 + GenerateRnd(5);
		item._iCorruption = static_cast<CorruptionType>(roll);
		if (item._iCorruption == CorruptionType::StatInversion) {
			item._iPLFR = -std::abs(item._iPLFR == 0 ? 25 : item._iPLFR);
			item._iPLDam += 35; // Supercharged damage in exchange for negative fire resist
		}
		outMessage = "OVERCHARGED +" + std::to_string(item._iTemperLevel) + " - CORRUPTED!";
	} else {
		outMessage = "Forged to +" + std::to_string(item._iTemperLevel) + " (Soulbound)!";
	}
	return true;
}

bool RerollItemAffixes(int playerId, Item &item, std::string &outMessage)
{
	if (playerId < 0 || playerId >= MAX_PLRS || item.isEmpty())
		return false;
	Player &player = Players[playerId];
	if (item._iSoulboundOwner != -1 && item._iSoulboundOwner != playerId) {
		outMessage = "Bound to another hero!";
		return false;
	}
	int cost = GetRerollEssenceCost(item);
	if (player.soulEssence < cost) {
		outMessage = "Need " + std::to_string(cost) + " Soul Essence!";
		return false;
	}
	player.soulEssence -= cost;
	item._iSoulboundOwner = static_cast<int8_t>(playerId);
	int power = std::min(30, 5 + gSurvival.currentWave * 2);
	AffixItemType affixType = AffixItemType::Misc;
	if (item._iClass == ICLASS_WEAPON) {
		affixType = (item._itype == ItemType::Bow) ? AffixItemType::Bow : AffixItemType::Weapon;
	} else if (item._iClass == ICLASS_ARMOR) {
		affixType = (item._itype == ItemType::Shield) ? AffixItemType::Shield : AffixItemType::Armor;
	}
	RerollItemPower(player, item, power, power + 10, affixType, true);
	outMessage = "Affixes Rerolled (Soulbound)!";
	return true;
}

bool InfuseBossMythic(int playerId, Item &item, int infusionChoice, std::string &outMessage)
{
	if (playerId < 0 || playerId >= MAX_PLRS || item.isEmpty())
		return false;
	Player &player = Players[playerId];
	if (player.bossEssence < 1) {
		outMessage = "Requires 1 Boss Essence!";
		return false;
	}
	player.bossEssence -= 1;
	item._iSoulboundOwner = static_cast<int8_t>(playerId);

	switch (infusionChoice % 4) {
	case 0: // Vampiric
		item._iFlags |= ItemSpecialEffect::StealLife5;
		outMessage = "Infused: Vampiric Life Steal!";
		break;
	case 1: // Arcane Conduit
		item._iPLMana += Fixed10_6::fromInt(25);
		item._iPLMag += 10;
		outMessage = "Infused: Arcane Conduit!";
		break;
	case 2: // Thorns / Fortified
		item._iPLAC += 25;
		item._iPLVit += 10;
		outMessage = "Infused: Titan Fortification!";
		break;
	default: // Swiftness
		item._iFlags |= ItemSpecialEffect::FastAttack;
		item._iPLDex += 10;
		outMessage = "Infused: Swiftness!";
		break;
	}
	return true;
}


const char *GetMercName(MercType type)
{
	switch (type) {
	case MercType::Vanguard:
		return "The Vanguard";
	case MercType::Ranger:
		return "The Ranger";
	case MercType::Acolyte:
		return "The Acolyte";
	default:
		return "None";
	}
}

int GetMercHireCost(MercType type)
{
	switch (type) {
	case MercType::Vanguard:
		return 500;
	case MercType::Ranger:
		return 650;
	case MercType::Acolyte:
		return 800;
	default:
		return 0;
	}
}

static void UpdateMercSkills(Player &player)
{
	if (gSurvival.merc.type == MercType::None || !gSurvival.merc.alive || leveltype == DTYPE_TOWN) {
		return;
	}
	Monster *merc = FindGolemForPlayer(player);
	if (merc == nullptr || merc->hitPoints <= 0) {
		return;
	}
	static int mercSkillTicks = 0;
	++mercSkillTicks;

	const int cooldown = (gSurvival.merc.type == MercType::Ranger) ? 30 : 30;
	if (mercSkillTicks < cooldown) {
		return;
	}
	mercSkillTicks = 0;

	// Acolyte passive heal/mana pulse when near the player
	if (gSurvival.merc.type == MercType::Acolyte && merc->position.tile.WalkingDistance(player.position.tile) <= 6) {
		const int healAmount = 8 + gSurvival.merc.level * 2;
		const Fixed26_6 heal = Fixed26_6::fromInt(healAmount);
		const Fixed26_6 manaHeal = Fixed26_6::fromInt(healAmount / 2);
		player._pHitPoints = std::min(player._pMaxHP, player._pHitPoints + heal);
		player._pHPBase = std::min(player._pMaxHPBase, player._pHPBase + heal);
		player._pMana = std::min(player._pMaxMana, player._pMana + manaHeal);
		player._pManaBase = std::min(player._pMaxManaBase, player._pManaBase + manaHeal);
	}

	if (gSurvival.merc.type == MercType::Vanguard) {
		return;
	}

	// Find nearest live non-ally enemy
	Monster *target = nullptr;
	int bestDist = 12;
	for (size_t i = 0; i < ActiveMonsterCount; ++i) {
		Monster &m = Monsters[ActiveMonsters[i]];
		if (m.hitPoints <= 0 || m.ai == MonsterAIID::Golem || m.getId() == merc->getId()) {
			continue;
		}
		const int dist = merc->position.tile.WalkingDistance(m.position.tile);
		if (dist < bestDist) {
			bestDist = dist;
			target = &m;
		}
	}
	if (target == nullptr) {
		return;
	}

	const Direction dir = GetDirection(merc->position.tile, target->position.tile);
	if (dir == Direction::NoDirection) {
		return;
	}
	MissileID missile = MissileID::Firebolt;
	switch (gSurvival.merc.element) {
	case MercElement::Fire:
		missile = (gSurvival.merc.type == MercType::Ranger) ? MissileID::Firebolt : MissileID::Firebolt;
		break;
	case MercElement::Ice:
		missile = (gSurvival.merc.type == MercType::Ranger) ? MissileID::SpectralArrow : MissileID::NovaBall;
		break;
	case MercElement::Lightning:
		missile = (gSurvival.merc.type == MercType::Ranger) ? MissileID::LightningBow : MissileID::ChargedBolt;
		break;
	}
	const int spllvl = std::clamp(gSurvival.merc.level / 2 + 1, 1, 15);
	const Item &wep = GetMercGearItem(MercEquipSlot::Weapon);
	const int wepBonus = wep.isEmpty() ? 0 : (wep._iMinDam + wep._iMaxDam);
	const int midam = 12 + gSurvival.merc.level * 4 + wepBonus;
	AddMissile(merc->position.tile, target->position.tile, dir, missile, TARGET_MONSTERS, player, midam, spllvl);
}

void SpawnMercForPlayer(const Player &player)
{
	if (gSurvival.merc.type == MercType::None || !gSurvival.merc.alive) {
		return;
	}
	Monster *existing = FindGolemForPlayer(player);
	if (existing != nullptr) {
		if (existing->hitPoints > 0 && existing->mode != MonsterMode::Death) {
			return;
		}
		M_ClearSquares(*existing);
		existing->position.tile = GolemHoldingCell;
		existing->hitPoints = {};
		existing->mode = MonsterMode::Stand;
	}
	if (player.getId() < MAX_PLRS) {
		const Monster &slot = Monsters[player.getId()];
		if (slot.position.tile != GolemHoldingCell && (slot.hitPoints > 0 || slot.mode == MonsterMode::Death)) {
			return;
		}
	}
	if (LevelMonsterTypeCount == 0) {
		auto added = AddMonsterType(MT_GOLEM, PLACE_SPECIAL);
		if (!added) {
			return;
		}
		if (!InitMonsterGFX(LevelMonsterTypes[*added])) {
			return;
		}
	}
	const uint8_t effectiveLevel = static_cast<uint8_t>(std::clamp(gSurvival.merc.level, 1, 20));
	static const Displacement offsets[] = {
		{ 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 },
		{ 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 },
	};
	for (const Displacement &off : offsets) {
		SpawnGolem(player, player.position.tile + off, effectiveLevel);
		if (FindGolemForPlayer(player) != nullptr) {
			break;
		}
	}
	Monster *merc = FindGolemForPlayer(player);
	if (merc == nullptr) {
		return;
	}
	if (leveltype == DTYPE_TOWN) {
		if (InDungeonBounds(merc->position.tile) && dMonster[merc->position.tile.x][merc->position.tile.y] == 1) {
			dMonster[merc->position.tile.x][merc->position.tile.y] = 0;
		}
		if (InDungeonBounds(merc->position.future) && dMonster[merc->position.future.x][merc->position.future.y] == 1) {
			dMonster[merc->position.future.x][merc->position.future.y] = 0;
		}
	}
	RecalculateMercCombatStats();
}

bool HireMercenary(int playerId, MercType type)
{
	if (type == MercType::None) {
		return false;
	}
	Player &player = Players[playerId];
	const int cost = GetMercHireCost(type);
	if (player._pGold < cost && !gSurvival.godMode) {
		return false;
	}
	if (!gSurvival.godMode) {
		TakePlrsMoney(cost);
		player._pGold = CalculateGold(player);
	}
	gSurvival.merc.type = type;
	gSurvival.merc.alive = true;
	if (gSurvival.merc.level < 1) {
		gSurvival.merc.level = 1;
	}
	SpawnMercForPlayer(player);
	UpdateMercSkills(player);
	return true;
}

bool ReviveMercenary(int playerId)
{
	if (gSurvival.merc.type == MercType::None) {
		return false;
	}
	Player &player = Players[playerId];
	const int cost = 250;
	if (player._pGold < cost && !gSurvival.godMode) {
		return false;
	}
	if (!gSurvival.godMode) {
		TakePlrsMoney(cost);
		player._pGold = CalculateGold(player);
	}
	gSurvival.merc.alive = true;
	if (playerId >= 0 && playerId < MAX_PLRS) {
		M_ClearSquares(Monsters[playerId]);
		Monsters[playerId].position.tile = GolemHoldingCell;
		Monsters[playerId].hitPoints = {};
		Monsters[playerId].mode = MonsterMode::Stand;
	}
	SpawnMercForPlayer(player);
	return true;
}


namespace {
Item sMercGear[static_cast<size_t>(MercEquipSlot::Count)];

constexpr Rectangle kMercHudRect { { 12, 12 }, { 56, 56 } };

void FillBox(const Surface &out, Rectangle rect, uint8_t color)
{
	const int x0 = std::max(0, rect.position.x);
	const int y0 = std::max(0, rect.position.y);
	const int x1 = std::min(out.w(), rect.position.x + rect.size.width);
	const int y1 = std::min(out.h(), rect.position.y + rect.size.height);
	for (int y = y0; y < y1; ++y) {
		for (int x = x0; x < x1; ++x) {
			out.SetPixel({ x, y }, color);
		}
	}
}

void StrokeBox(const Surface &out, Rectangle rect, uint8_t color)
{
	const int x0 = std::max(0, rect.position.x);
	const int y0 = std::max(0, rect.position.y);
	const int x1 = std::min(out.w() - 1, rect.position.x + rect.size.width - 1);
	const int y1 = std::min(out.h() - 1, rect.position.y + rect.size.height - 1);
	if (x1 <= x0 || y1 <= y0) {
		return;
	}
	for (int x = x0; x <= x1; ++x) {
		out.SetPixel({ x, y0 }, color);
		out.SetPixel({ x, y1 }, color);
	}
	for (int y = y0; y <= y1; ++y) {
		out.SetPixel({ x0, y }, color);
		out.SetPixel({ x1, y }, color);
	}
}

bool CanMercEquipInSlot(const Item &item, MercEquipSlot slot)
{
	if (item.isEmpty()) {
		return false;
	}
	switch (slot) {
	case MercEquipSlot::Helm:
		return item._itype == ItemType::Helm;
	case MercEquipSlot::Armor:
		return item._itype == ItemType::LightArmor || item._itype == ItemType::MediumArmor || item._itype == ItemType::HeavyArmor;
	case MercEquipSlot::Weapon:
		return item._itype == ItemType::Sword || item._itype == ItemType::Axe || item._itype == ItemType::Mace || item._itype == ItemType::Bow || item._itype == ItemType::Staff;
	case MercEquipSlot::Shield:
		return item._itype == ItemType::Shield;
	default:
		return false;
	}
}

OptionalOwnedClxSpriteList sMercPaperdollCels;
MercType sMercPaperdollType = MercType::None;

std::optional<ClxSpriteList> GetMercPaperdollSpriteList(MercType type)
{
	if (!sMercPaperdollCels || sMercPaperdollType != type) {
		const char *celPath = "data\\inv\\inv";
		if (type == MercType::Ranger) {
			celPath = "data\\inv\\inv_rog";
		} else if (type == MercType::Acolyte) {
			celPath = "data\\inv\\inv_sor";
		}
		sMercPaperdollCels = LoadCel(celPath, static_cast<uint16_t>(SidePanelSize.width));
		sMercPaperdollType = type;
	}
	if (!sMercPaperdollCels) {
		return std::nullopt;
	}
	return ClxSpriteList(*sMercPaperdollCels);
}

Rectangle GetMercSlotRect(size_t idx)
{
	const Point base = GetLeftPanel().position;
	static const Point kPaperdollPos[4] = {
		{ 133, 59 },  // Helm (2x2)
		{ 133, 160 }, // Armor/Chest (2x3)
		{ 17, 160 },  // Weapon/Left Hand (2x3)
		{ 248, 160 }, // Shield/Right Hand (2x3)
	};
	static const Size kPaperdollSize[4] = {
		{ 2 * InventorySlotSizeInPixels.width, 2 * InventorySlotSizeInPixels.height },
		{ 2 * InventorySlotSizeInPixels.width, 3 * InventorySlotSizeInPixels.height },
		{ 2 * InventorySlotSizeInPixels.width, 3 * InventorySlotSizeInPixels.height },
		{ 2 * InventorySlotSizeInPixels.width, 3 * InventorySlotSizeInPixels.height },
	};
	const size_t i = idx % 4;
	return { { base.x + kPaperdollPos[i].x, base.y + kPaperdollPos[i].y }, kPaperdollSize[i] };
}

Rectangle GetMercElementRect(size_t idx)
{
	const Point base = GetLeftPanel().position;
	return { { base.x + 18 + static_cast<int>(idx) * 96, base.y + 278 }, { 90, 26 } };
}

Rectangle GetMercReviveRect()
{
	const Point base = GetLeftPanel().position;
	return { { base.x + 18, base.y + 312 }, { 148, 26 } };
}

Rectangle GetMercCloseRect()
{
	const Point base = GetLeftPanel().position;
	return { { base.x + 226, base.y + 312 }, { 76, 26 } };
}
} // namespace

Item &GetMercGearItem(MercEquipSlot slot)
{
	return sMercGear[static_cast<size_t>(slot) % static_cast<size_t>(MercEquipSlot::Count)];
}

void RecalculateMercCombatStats()
{
	if (MyPlayer == nullptr || gSurvival.merc.type == MercType::None) {
		return;
	}
	Monster *merc = FindGolemForPlayer(*MyPlayer);
	if (merc == nullptr) {
		return;
	}
	int bonusHp = 0;
	int bonusAc = 0;
	int bonusMin = 0;
	int bonusMax = 0;
	for (size_t i = 0; i < static_cast<size_t>(MercEquipSlot::Count); ++i) {
		const Item &it = sMercGear[i];
		if (it.isEmpty()) {
			continue;
		}
		bonusAc += std::max<int>(0, it._iAC);
		bonusHp += std::max<int>(0, static_cast<int>(it._iPLHP.raw() >> 6));
		bonusMin += std::max<int>(0, it._iMinDam);
		bonusMax += std::max<int>(0, it._iMaxDam);
	}
	const int lvl = std::max(1, gSurvival.merc.level);
	int baseHp = (120 + lvl * 35) * 64;
	int baseAc = 10 + lvl * 2;
	int baseMin = 6 + lvl * 2;
	int baseMax = 12 + lvl * 3;
	switch (gSurvival.merc.type) {
	case MercType::Vanguard:
		baseHp = (baseHp * 3) / 2;
		baseAc += 15;
		break;
	case MercType::Ranger:
		baseMin += 4;
		baseMax += 8;
		baseAc += 8;
		break;
	case MercType::Acolyte:
		baseHp = (baseHp * 5) / 4;
		baseMin += 3;
		baseMax += 6;
		break;
	default:
		break;
	}
	merc->maxHitPoints = Fixed26_6::fromRaw(baseHp + bonusHp * 64);
	merc->hitPoints = merc->maxHitPoints;
	merc->armorClass = static_cast<uint8_t>(std::clamp(baseAc + bonusAc, 0, 250));
	merc->minDamage = static_cast<uint8_t>(std::clamp(baseMin + bonusMin, 1, 250));
	merc->maxDamage = static_cast<uint8_t>(std::clamp(std::max(baseMin + bonusMin, baseMax + bonusMax), 1, 255));
}

void DrawSurvivalMercHud(const Surface &out)
{
	if (gSurvival.merc.type == MercType::None) {
		return;
	}
	FillBox(out, kMercHudRect, 0);
	StrokeBox(out, kMercHudRect, gSurvival.merc.panelOpen ? 195 : 170);

	const char *tag = "VGD";
	if (gSurvival.merc.type == MercType::Ranger) {
		tag = "RNG";
	} else if (gSurvival.merc.type == MercType::Acolyte) {
		tag = "ACO";
	}
	DrawString(out, tag, { { kMercHudRect.position.x, kMercHudRect.position.y + 5 }, { kMercHudRect.size.width, 14 } },
	    { .flags = UiFlags::ColorWhitegold | UiFlags::AlignCenter });

	char lvlBuf[24];
	snprintf(lvlBuf, sizeof(lvlBuf), "Lv.%d", gSurvival.merc.level);
	DrawString(out, lvlBuf, { { kMercHudRect.position.x, kMercHudRect.position.y + 20 }, { kMercHudRect.size.width, 12 } },
	    { .flags = UiFlags::ColorWhite | UiFlags::AlignCenter });

	// HP bar
	const Rectangle hpBg { { kMercHudRect.position.x + 6, kMercHudRect.position.y + 35 }, { kMercHudRect.size.width - 12, 6 } };
	FillBox(out, hpBg, 140);
	int hpPct = gSurvival.merc.alive ? 100 : 0;
	if (gSurvival.merc.alive && MyPlayer != nullptr) {
		const Monster *merc = FindGolemForPlayer(*MyPlayer);
		if (merc != nullptr && merc->maxHitPoints > 0) {
			hpPct = std::clamp<int>((merc->hitPoints.raw() * 100) / merc->maxHitPoints.raw(), 0, 100);
		}
	}
	if (hpPct > 0) {
		const int fillW = std::max(1, (hpBg.size.width * hpPct) / 100);
		FillBox(out, { hpBg.position, { fillW, hpBg.size.height } }, 122);
	}
	if (gSurvival.merc.alive) {
		DrawString(out, "GEAR", { { kMercHudRect.position.x, kMercHudRect.position.y + 43 }, { kMercHudRect.size.width, 12 } },
		    { .flags = UiFlags::ColorWhitegold | UiFlags::AlignCenter });
	} else {
		DrawString(out, "DEAD", { { kMercHudRect.position.x, kMercHudRect.position.y + 43 }, { kMercHudRect.size.width, 12 } },
		    { .flags = UiFlags::ColorRed | UiFlags::AlignCenter });
	}
}

void DrawSurvivalMercPanel(const Surface &out)
{
	if (!gSurvival.merc.panelOpen || gSurvival.merc.type == MercType::None) {
		return;
	}
	const Rectangle panel = GetLeftPanel();
	FillBox(out, panel, 0);

	const std::optional<ClxSpriteList> paperdoll = GetMercPaperdollSpriteList(gSurvival.merc.type);
	if (paperdoll) {
		ClxDraw(out, { panel.position.x, panel.position.y + 351 }, (*paperdoll)[0]);
	}

	const Rectangle lowerBox { { panel.position.x + 6, panel.position.y + 248 }, { panel.size.width - 12, panel.size.height - 254 } };
	FillBox(out, lowerBox, 0);
	StrokeBox(out, lowerBox, 170);
	StrokeBox(out, panel, 195);

	const Rectangle headerBox { { panel.position.x + 14, panel.position.y + 10 }, { panel.size.width - 28, 22 } };
	FillBox(out, headerBox, 0);
	StrokeBox(out, headerBox, 170);
	char title[64];
	snprintf(title, sizeof(title), "%s  Lv.%d", GetMercName(gSurvival.merc.type), gSurvival.merc.level);
	DrawString(out, title, { { headerBox.position.x, headerBox.position.y + 4 }, { headerBox.size.width, 16 } },
	    { .flags = UiFlags::ColorWhitegold | UiFlags::AlignCenter });

	for (size_t i = 0; i < 4; ++i) {
		const Rectangle r = GetMercSlotRect(i);
		const Item &it = sMercGear[i];
		if (!it.isEmpty()) {
			InvDrawSlotBack(out, r.position, r.size, it._iMagical);
			const int cursId = it._iCurs + CURSOR_FIRSTITEM;
			const Size frameSize = GetInvItemSize(cursId);
			int drawX = r.position.x;
			int drawY = r.position.y;
			if (i != static_cast<size_t>(MercEquipSlot::Helm)) {
				drawX += frameSize.width == InventorySlotSizeInPixels.width ? INV_SLOT_HALF_SIZE_PX : 0;
				drawY += frameSize.height == (3 * InventorySlotSizeInPixels.height) ? 0 : -INV_SLOT_HALF_SIZE_PX;
			}
			const ClxSprite sprite = GetInvItemSprite(cursId);
			DrawItem(it, out, { drawX, drawY }, sprite);
		} else if (r.contains(MousePosition)) {
			StrokeBox(out, r, 195);
		}
	}

	int curHp = 0;
	int maxHp = 0;
	int ac = 0;
	int minD = 0;
	int maxD = 0;
	if (MyPlayer != nullptr) {
		const Monster *merc = FindGolemForPlayer(*MyPlayer);
		if (merc != nullptr) {
			curHp = std::max(0, static_cast<int>(merc->hitPoints.raw() >> 6));
			maxHp = std::max(1, static_cast<int>(merc->maxHitPoints.raw() >> 6));
			ac = merc->armorClass;
			minD = merc->minDamage;
			maxD = merc->maxDamage;
		}
	}
	char statsBuf[80];
	snprintf(statsBuf, sizeof(statsBuf), "HP %d/%d   AC %d   DMG %d-%d", curHp, maxHp, ac, minD, maxD);
	DrawString(out, statsBuf, { { panel.position.x + 12, panel.position.y + 256 }, { panel.size.width - 24, 16 } },
	    { .flags = UiFlags::ColorWhitegold | UiFlags::AlignCenter });

	static const char *kElemNames[3] = { "FIRE", "ICE", "LTNG" };
	for (size_t i = 0; i < 3; ++i) {
		const Rectangle er = GetMercElementRect(i);
		const bool selected = (static_cast<size_t>(gSurvival.merc.element) == i);
		FillBox(out, er, selected ? 140 : 12);
		StrokeBox(out, er, selected ? 195 : 170);
		if (selected) {
			DrawString(out, kElemNames[i], { { er.position.x, er.position.y + 6 }, { er.size.width, 14 } },
			    { .flags = UiFlags::ColorWhitegold | UiFlags::AlignCenter });
		} else {
			DrawString(out, kElemNames[i], { { er.position.x, er.position.y + 6 }, { er.size.width, 14 } },
			    { .flags = UiFlags::ColorWhite | UiFlags::AlignCenter });
		}
	}

	if (!gSurvival.merc.alive) {
		const Rectangle rr = GetMercReviveRect();
		FillBox(out, rr, 140);
		StrokeBox(out, rr, 195);
		DrawString(out, "REVIVE (250g)", { { rr.position.x, rr.position.y + 6 }, { rr.size.width, 14 } },
		    { .flags = UiFlags::ColorWhitegold | UiFlags::AlignCenter });
	}

	const Rectangle cr = GetMercCloseRect();
	FillBox(out, cr, 15);
	StrokeBox(out, cr, 170);
	DrawString(out, "CLOSE", { { cr.position.x, cr.position.y + 6 }, { cr.size.width, 14 } },
	    { .flags = UiFlags::ColorWhite | UiFlags::AlignCenter });
}

bool IsSurvivalMercPanelOpen()
{
	return gSurvival.merc.type != MercType::None && gSurvival.merc.panelOpen;
}

bool CheckSurvivalMercClick(Point mousePos)
{
	if (gSurvival.merc.type == MercType::None) {
		return false;
	}
	if (kMercHudRect.contains(mousePos)) {
		gSurvival.merc.panelOpen = !gSurvival.merc.panelOpen;
		if (gSurvival.merc.panelOpen) {
			CharFlag = false;
			if (QuestLogIsOpen) { QuestlogESC(); }
			IsStashOpen = false;
			IsVisualStoreOpen = false;
			invflag = true;
		}
		return true;
	}
	if (!gSurvival.merc.panelOpen || !GetLeftPanel().contains(mousePos)) {
		return false;
	}

	for (size_t i = 0; i < 4; ++i) {
		if (GetMercSlotRect(i).contains(mousePos) && MyPlayer != nullptr) {
			const MercEquipSlot slot = static_cast<MercEquipSlot>(i);
			Item &equipped = sMercGear[i];
			if (!MyPlayer->HoldItem.isEmpty()) {
				if (CanMercEquipInSlot(MyPlayer->HoldItem, slot)) {
					Item prev = equipped;
					equipped = MyPlayer->HoldItem.pop();
					if (!prev.isEmpty()) {
						MyPlayer->HoldItem = prev;
						NewCursor(MyPlayer->HoldItem);
					} else {
						NewCursor(CURSOR_HAND);
					}
					RecalculateMercCombatStats();
				}
			} else if (pcursinvitem >= INVITEM_INV_FIRST && pcursinvitem < INVITEM_INV_FIRST + InventoryGridCells) {
				const int gridCell = pcursinvitem - INVITEM_INV_FIRST;
				const int invVal = MyPlayer->InvGrid[gridCell];
				if (invVal != 0) {
					const int invIdx = std::abs(invVal) - 1;
					if (invIdx >= 0 && invIdx < MyPlayer->_pNumInv && CanMercEquipInSlot(MyPlayer->InvList[invIdx], slot)) {
						Item picked = MyPlayer->InvList[invIdx];
						MyPlayer->RemoveInvItem(invIdx);
						Item prev = equipped;
						equipped = picked;
						if (!prev.isEmpty() && !AutoPlaceItemInInventory(*MyPlayer, prev, false)) {
							MyPlayer->HoldItem = prev;
							NewCursor(MyPlayer->HoldItem);
						}
						RecalculateMercCombatStats();
					}
				}
			} else if (!equipped.isEmpty()) {
				if (AutoPlaceItemInInventory(*MyPlayer, equipped, false)) {
					equipped.clear();
				} else {
					MyPlayer->HoldItem = equipped;
					equipped.clear();
					NewCursor(MyPlayer->HoldItem);
				}
				RecalculateMercCombatStats();
			}
			return true;
		}
	}

	for (size_t i = 0; i < 3; ++i) {
		if (GetMercElementRect(i).contains(mousePos)) {
			gSurvival.merc.element = static_cast<MercElement>(i);
			return true;
		}
	}

	if (!gSurvival.merc.alive && GetMercReviveRect().contains(mousePos) && MyPlayer != nullptr) {
		ReviveMercenary(MyPlayer->getId());
		return true;
	}

	if (GetMercCloseRect().contains(mousePos)) {
		gSurvival.merc.panelOpen = false;
		return true;
	}

	return true;
}

} // namespace devilution

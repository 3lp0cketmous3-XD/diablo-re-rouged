#pragma once

#include <cstdint>
#include "engine/point.hpp"

namespace devilution {

struct Item;

enum class SurvivalState : uint8_t {
	Inactive,
	PrepPhase,
	SpawningWave,
	InCombat,
	GameOver
};

enum class CorruptionType : uint8_t {
	None = 0,
	UnstableRift,
	BloodPact,
	ManaVolatility,
	CursedGravity,
	StatInversion
};

enum class MercType : uint8_t {
	None = 0,
	Vanguard,
	Ranger,
	Acolyte
};

enum class MercElement : uint8_t {
	Fire = 0,
	Ice,
	Lightning
};

enum class MercEquipSlot : size_t {
	Helm = 0,
	Armor = 1,
	Weapon = 2,
	Shield = 3,
	Count = 4
};

struct MercState {
	MercType type = MercType::None;
	MercElement element = MercElement::Fire;
	bool alive = false;
	bool panelOpen = false;
	int level = 1;
	int xp = 0;
};

struct SurvivalSession {
	bool enabled = false;
	bool godMode = false;
	SurvivalState state = SurvivalState::Inactive;
	int currentWave = 0;
	int stateTimerTicks = 0;
	int surgesRemaining = 0;
	int surgeCooldownTicks = 0;
	int monstersRemaining = 0;
	Point arenaCenter = { 48, 48 };
	MercState merc;
};

extern SurvivalSession gSurvival;

struct Player;
void GiveSurvivalStarterKit(Player &player);
void EnsureSurvivalStarterKit(int playerId);
void ActivateEndlessWarScroll(int playerId);
void ProcessSurvivalTick();
void OnSurvivalMonsterKilled(int monsterIndex, int killerPlayerId);
void TriggerChaoticCorruptionProc(int playerId, CorruptionType type, bool isSpellCast);
void CheckPlayerCorruptionProcs(int playerId, bool isSpellCast);

// Griswold Enchanting Helpers
int GetForgeEssenceCost(const Item &item);
int GetRerollEssenceCost(const Item &item);
bool ForgeOrOverchargeItem(int playerId, Item &item, std::string &outMessage);
bool RerollItemAffixes(int playerId, Item &item, std::string &outMessage);
bool InfuseBossMythic(int playerId, Item &item, int infusionChoice, std::string &outMessage);

// Mercenary Helpers
struct Surface;
const char *GetMercName(MercType type);
int GetMercHireCost(MercType type);
bool HireMercenary(int playerId, MercType type);
bool ReviveMercenary(int playerId);
void SpawnMercForPlayer(const Player &player);
Item &GetMercGearItem(MercEquipSlot slot);
void RecalculateMercCombatStats();
void DrawSurvivalMercHud(const Surface &out);
void DrawSurvivalMercPanel(const Surface &out);
bool IsSurvivalMercPanelOpen();
bool CheckSurvivalMercClick(Point mousePos);

} // namespace devilution

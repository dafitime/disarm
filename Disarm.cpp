// DisarmTool
#include <Debug.h>
#include <kenshi/Globals.h>
#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/StateBroadcastData.h>
#include <kenshi/Inventory.h>
#include <kenshi/Item.h>
#include <kenshi/Faction.h>
#include <kenshi/Gear.h>
#include <kenshi/CharMovement.h>
#include <kenshi/PhysicsActual.h>
#include <kenshi/util/UtilityT.h>
#include <ogre/OgreEntity.h>
#include <ogre/OgreSceneNode.h>
#include <ogre/Math/Simple/OgreAabb.h>
#include <kenshi/util/lektor.h>
#include <kenshi/util/OgreUnordered.h>
#include <kenshi/InputHandler.h>
#include <kenshi/CharStats.h>
#include <kenshi/LocaleInfo.h>
#include <kenshi/gui/OptionsWindow.h>
#include <kenshi/gui/ForgottenGUI.h>
#include <kenshi/gui/DatapanelGUI.h>
#include <kenshi/gui/DataPanelLine.h>
#include <kenshi/gui/InventoryGUI.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Widget.h>
#include <mygui/MyGUI_TabControl.h>
#include <mygui/MyGUI_TabItem.h>
#include <mygui/MyGUI_Delegate.h>
#include <mygui/MyGUI_InputManager.h>
#include <mygui/common/baselayout/BaseLayout.h>
#include <core/Functions.h>
#include <kenshi/Building/UseableStuff.h>
#include <kenshi/Dialogue.h>
#include <kenshi/util/StringPair.h>
#include <new>
#include <vector>
#include <string>
#include <cstdlib>
#include <sstream>
#include <fstream>
#include <algorithm>
#include <cctype>
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <cmath>

// ContextMenu itself is already fully defined by kenshi/PlayerInterface.h
// (already included above), showContextMenu and all — including the real
// kenshi/gui/ContextMenu.h as well conflicts (duplicate class definition,
// two SDK headers disagreeing). ContextMenuGUI, however, is only forward-
// declared there, so it still needs this layout-compatible stub.
class ContextMenuGUI : public wraps::BaseLayout, public Ogre::GeneralAllocatedObject
{
public:
    hand contextMenuTarget;
    std::string name;
    void* nameText;
    MyGUI::Widget* optionsList;
    MyGUI::types::TCoord<int> optionCoords;
    MyGUI::types::TCoord<int> buttonCoords;
    MyGUI::types::TCoord<int> valueCoords;
};

// ============================================================================
// CONFIG
// ============================================================================
// Runtime-tunable via the in-game Options > DISARM SETTINGS window (see
// OPTIONS TAB section, near the bottom) and persisted to DisarmSettings.ini
// next to the plugin DLL. Only the handful of settings an average player can
// actually make sense of are exposed here; the rest (approach/fallback
// distances, timing, XP gain, etc.) are algorithm-internal tuning and stay
// as plain compile-time constants below, same as progress epsilon etc.
struct DisarmConfig {
    bool  modEnabled;          // master on/off
    bool  allowStolenFlag;     // if false, disarmed weapons are never owner-tagged, so picking them up can never count as theft
    float chanceMultiplier;    // global scalar applied to the sleeping/awake success-chance formulas (not to the guaranteed 0%/100% cases)
    bool  destroyInsteadOfDrop;// if true, disarmed weapons are deleted instead of dropped on the ground
    bool  kickEnabled;         // master on/off for the Kick feature specifically
    float kickDistance;        // base distance a kicked item is moved (randomized up to +6 more each kick)
    bool  allowAIRearm;        // if true, actively force-queues the native FIND_WEAPON order for characters we disarmed so they reliably try to rearm, instead of leaving it to vanilla's own inconsistent AI consideration
    bool  koDropEnabled;       // master on/off for weapons dropping on knockout
    float koDropChanceMultiplier; // global scalar applied to the strength/athletics-based KO drop chance formula

    // v100 (VS2010) doesn't support C++11 in-class member initializers —
    // defaults live in this constructor instead.
    DisarmConfig()
        : modEnabled(true), allowStolenFlag(true),
          chanceMultiplier(1.0f), destroyInsteadOfDrop(false),
          kickEnabled(true), kickDistance(25.0f), allowAIRearm(true),
          koDropEnabled(true), koDropChanceMultiplier(1.0f)
    {}
};
static DisarmConfig g_cfg;

#define DISARM_APPROACH_DIST         18.0f
#define DISARM_FALLBACK_MAX_DIST     28.0f
#define DISARM_STAGNANT_CYCLES       10
#define DISARM_HARD_TIMEOUT_MS       5000
#define DISARM_STEALTH_XP_GAIN       15.0f
#define DISARM_ALLOW_DISARM_OWN_SQUAD false
#define DISARM_TRIGGER_CAUGHT_ON_FAIL true
#define DISARM_PROGRESS_EPSILON   0.5f
#define DISARM_REPATH_INTERVAL_MS 300
#define DISARM_BTN_WIDTH_EXTRA    3
#define DISARM_BTN_HEIGHT_SHRINK  3
#define DISARM_PCT_RIGHT_MARGIN       13
#define DISARM_PCT_RIGHT_MARGIN_100   12
#define DISARM_HARD_MAX_DIST      30.0f

#define DISARM_KICK_RANGE       6.0f    // distance at which the actor is close enough to kick
#define DISARM_KICK_DISTANCE_VARY 6.0f  // random amount added on top of g_cfg.kickDistance each kick
#define DISARM_KICK_TIMEOUT_MS  8000    // give up walking to the item after this long

// ============================================================================
// SETTINGS PERSISTENCE
// ============================================================================
// Plain key=value INI next to Disarm.dll itself (not the game exe, and not
// any other mod's file) — found via GetModuleHandleExA on our own function
// address, so this works regardless of what folder the mod is installed
// under. No dependency on any other plugin's settings framework.
static std::string GetSettingsIniPath()
{
    HMODULE hSelf = NULL;
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(&GetSettingsIniPath),
        &hSelf);
    if (hSelf == NULL) return "";

    char path[MAX_PATH];
    DWORD len = GetModuleFileNameA(hSelf, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return "";

    std::string p(path, len);
    size_t slash = p.find_last_of("\\/");
    if (slash == std::string::npos) return "";
    return p.substr(0, slash + 1) + "DisarmSettings.ini";
}

static void SaveDisarmSettings()
{
    std::string path = GetSettingsIniPath();
    if (path.empty()) return;
    std::ofstream file(path.c_str(), std::ios::trunc);
    if (!file.is_open()) return;
    file << "[Disarm]\n";
    file << "Enabled=" << (g_cfg.modEnabled ? 1 : 0) << "\n";
    file << "AllowStolenFlag=" << (g_cfg.allowStolenFlag ? 1 : 0) << "\n";
    file << "ChanceMultiplier=" << g_cfg.chanceMultiplier << "\n";
    file << "KickEnabled=" << (g_cfg.kickEnabled ? 1 : 0) << "\n";
    file << "KickDistance=" << g_cfg.kickDistance << "\n";
    file << "AllowAIRearm=" << (g_cfg.allowAIRearm ? 1 : 0) << "\n";
    file << "KODropEnabled=" << (g_cfg.koDropEnabled ? 1 : 0) << "\n";
    file << "KODropChanceMultiplier=" << g_cfg.koDropChanceMultiplier << "\n";
    file << "DestroyInsteadOfDrop=" << (g_cfg.destroyInsteadOfDrop ? 1 : 0) << "\n";
}

static void LoadDisarmSettings()
{
    std::string path = GetSettingsIniPath();
    if (path.empty()) return;
    std::ifstream file(path.c_str());
    if (!file.is_open()) return;

    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        if (key == "Enabled")               g_cfg.modEnabled       = (val != "0");
        else if (key == "AllowStolenFlag")  g_cfg.allowStolenFlag  = (val != "0");
        else if (key == "ChanceMultiplier") g_cfg.chanceMultiplier = (float)atof(val.c_str());
        else if (key == "DestroyInsteadOfDrop") g_cfg.destroyInsteadOfDrop = (val != "0");
        else if (key == "KickEnabled")      g_cfg.kickEnabled      = (val != "0");
        else if (key == "KickDistance")     g_cfg.kickDistance     = (float)atof(val.c_str());
        else if (key == "AllowAIRearm")     g_cfg.allowAIRearm     = (val != "0");
        else if (key == "KODropEnabled")    g_cfg.koDropEnabled    = (val != "0");
        else if (key == "KODropChanceMultiplier") g_cfg.koDropChanceMultiplier = (float)atof(val.c_str());
        // Older ini files may still have ApproachDist/FallbackMaxDist/
        // StagnantCycles/HardTimeoutMs/AllowDisarmOwnSquad/StealthXpGain/
        // TriggerCaughtOnFail from a previous version — silently ignored,
        // those are compile-time constants now.
    }
}

// ============================================================================
// STATE
// ============================================================================
static hand g_disarmTarget;
static std::vector<MyGUI::Widget*> g_customWidgets; // stored directly — no findWidgetT
static int  g_buttonCounter = 0;
static ContextMenu* g_activeMenu = NULL;
void (*ContextMenu_show_orig)(ContextMenu*, bool, RootObject*) = NULL;
static DWORD g_queuedStartMs = 0;
void (*PlayerInterface_addOrderSelectedCharacters_orig)(PlayerInterface*, Building*, TaskType, RootObject*, bool, bool, const Ogre::Vector3&) = NULL;
void (*Crossbow_createEntityEquip_orig)(Crossbow*, Ogre::Entity*, Ogre::SceneNode*) = NULL;
void (*Item_itemEntityCreated_orig)(Item*, Ogre::Entity*) = NULL;

struct DisarmedTrack {
    hand npcHandle;
    hand weaponHandle;
    bool orderIssued;
};
static std::vector<DisarmedTrack> g_disarmedTracks;

struct StretchedWidget {
    MyGUI::Widget* widget;
    int originalHeight;
    int targetHeight;
};
static std::vector<StretchedWidget> g_stretchedParents;
static bool g_disarmRowActive = false;

struct XbowDiag {
    hand  itemHandle;
    void* savedEntity;
    DWORD createdMs;
};
static std::vector<XbowDiag> g_xbowDiags;
#define XBOW_DIAG_TIMEOUT_MS 10000

// Characters we disarmed, tracked so we can force-queue a native FIND_WEAPON
// order for them (see ProcessRearmQueue) instead of relying on vanilla's own
// AI consideration for that goal, which testing showed to be inconsistent —
// it's one candidate among many the AI scores each think-cycle and often
// just loses out to other priorities entirely.
struct RearmCandidate {
    hand  characterHandle;
    DWORD addedMs;
    DWORD lastOrderMs;
};
static std::vector<RearmCandidate> g_rearmCandidates;
#define DISARM_REARM_TIMEOUT_MS 60000
#define DISARM_REARM_RETRY_MS   4000

static void QueueRearmCandidate(Character* c)
{
    if (c == NULL) return;
    RearmCandidate rc;
    rc.characterHandle = hand(c);
    rc.addedMs    = GetTickCount();
    rc.lastOrderMs = 0;
    g_rearmCandidates.push_back(rc);
}

static int g_mainListDiff = -1; // constant: mMainWidget.height - optionsList.height (decoration)

static bool  g_queuedDisarmActive  = false;
static hand  g_queuedActor;
static hand  g_queuedTarget;
static DWORD g_queuedLastMoveMs    = 0;
static float g_queuedLastDist      = -1.0f;
static float g_queuedBestDist      = -1.0f;
static int   g_queuedStagnantCount = 0;
static float g_queuedLastOrderX = 0.0f;
static float g_queuedLastOrderZ = 0.0f;
static bool  g_queuedOrderIssued = false;
static DWORD g_queuedLastDistSampleMs = 0;
static int   g_queuedMovingAwayCount  = 0;

// ---- Kick (loose weapon on the ground) ----
static hand  g_kickTarget;          // set when the Kick row is injected, read by the click handler
static bool  g_queuedKickActive = false;
static hand  g_queuedKickActor;
static hand  g_queuedKickItem;
static DWORD g_queuedKickStartMs = 0;

// ============================================================================
// VELOCITY ESTIMATION / INTERCEPT MATH
// ============================================================================
static float g_targetLastX = 0.0f, g_targetLastZ = 0.0f;
static DWORD g_targetSampleMs = 0;
static float g_targetVelX = 0.0f, g_targetVelZ = 0.0f;

static float g_actorLastX = 0.0f, g_actorLastZ = 0.0f;
static DWORD g_actorSampleMs = 0;
static float g_actorSpeedEstimate = 3.0f;

static void ResetVelocityEstimates()
{
    g_targetSampleMs = 0;
    g_actorSampleMs  = 0;
    g_targetVelX = 0.0f; g_targetVelZ = 0.0f;
}

static void UpdateVelocityEstimates(Ogre::Vector3 ap, Ogre::Vector3 tp)
{
    DWORD now = GetTickCount();

    if (g_targetSampleMs != 0) {
        float dt = (now - g_targetSampleMs) / 1000.0f;
        if (dt > 0.05f) {
            g_targetVelX = (tp.x - g_targetLastX) / dt;
            g_targetVelZ = (tp.z - g_targetLastZ) / dt;
        }
    }
    g_targetLastX = tp.x; g_targetLastZ = tp.z; g_targetSampleMs = now;

    if (g_actorSampleMs != 0) {
        float dt = (now - g_actorSampleMs) / 1000.0f;
        if (dt > 0.05f) {
            float adx = ap.x - g_actorLastX, adz = ap.z - g_actorLastZ;
            float speed = sqrt(adx*adx + adz*adz) / dt;
            if (speed > 0.5f) g_actorSpeedEstimate = speed;
        }
    }
    g_actorLastX = ap.x; g_actorLastZ = ap.z; g_actorSampleMs = now;
}

static Ogre::Vector3 ComputeInterceptPoint(Ogre::Vector3 ap, Ogre::Vector3 tp)
{
    float dx = tp.x - ap.x, dz = tp.z - ap.z;
    float vx = g_targetVelX, vz = g_targetVelZ;
    float Sa = g_actorSpeedEstimate;

    float a = (vx*vx + vz*vz) - (Sa*Sa);
    float b = 2.0f * (dx*vx + dz*vz);
    float c = (dx*dx + dz*dz);

    float t = -1.0f;
    if (fabs(a) < 0.0001f) {
        if (fabs(b) > 0.0001f) t = -c / b;
    } else {
        float disc = b*b - 4.0f*a*c;
        if (disc >= 0.0f) {
            float sq = sqrt(disc);
            float t1 = (-b + sq) / (2.0f*a);
            float t2 = (-b - sq) / (2.0f*a);
            if (t1 > 0.0f && t2 > 0.0f) t = (t1 < t2) ? t1 : t2;
            else if (t1 > 0.0f) t = t1;
            else if (t2 > 0.0f) t = t2;
        }
    }

    if (t <= 0.0f || t > 8.0f) {
        return tp;
    }

    Ogre::Vector3 result = tp;
    result.x = tp.x + vx*t;
    result.z = tp.z + vz*t;
    return result;
}


// ============================================================================
// HELPERS
// ============================================================================
static float GetStealthSkill(Character* actor)
{
    if (actor == NULL) return 0.0f;
    CharStats* stats = actor->getStats();
    if (stats == NULL) return 0.0f;
    return stats->stealth;
}

static std::string FloatToStr(float v)
{
    std::ostringstream oss;
    oss << v;
    return oss.str();
}

static bool IsCharacterSleeping(Character* c)
{
    if (c == NULL || c->isDown() || c->isDead()) return false;
    if (c->inSomething == IN_BED) return true;
    if (c->inWhat.isValid()) {
        RootObject* obj = c->inWhat.getRootObject();
        if (obj != NULL) {
            std::string n = obj->displayName;
            std::transform(n.begin(), n.end(), n.begin(), ::tolower);
            if (n.find("bed")   != std::string::npos ||
                n.find("camp")  != std::string::npos ||
                n.find("cot")   != std::string::npos ||
                n.find("sleep") != std::string::npos) return true;
        }
    }
    StateBroadcastData* b = c->stateBroadcast;
    if (b != NULL && b->isSleeping) return true;
    return false;
}

// ============================================================================
// LOCALIZATION
// ============================================================================
// Keyed off Kenshi's own active locale (LocaleManager::getCurrentLocale()->id,
// e.g. "es_ES", "de_DE" — the same IDs as the folders under Kenshi's own
// locale/ directory), NOT MyGUI's separate LanguageManager, which Kenshi does
// not use for its own button captions and would not reflect the player's
// actual language choice.
// NOTE: translations below are best-effort and unverified by native
// speakers for ru_RU/ja_JP/ko_KR/zh_CN — worth a native-speaker check before
// shipping, but the lookup mechanism itself is correct and safe to rely on.
static std::string GetDisarmLabel()
{
    LocaleManager* lm = LocaleManager::getInstance();
    LocaleInfo* locale = (lm != NULL) ? lm->getCurrentLocale() : NULL;
    std::string id = (locale != NULL) ? locale->id : "en_GB";

    if (id == "de_DE") return "Entwaffnen";
    if (id == "es_ES") return "Desarmar";
    if (id == "fr_FR") return "D\xC3\xA9sarmer";                                  // Désarmer
    if (id == "pt_BR") return "Desarmar";
    if (id == "ru_RU") return "\xD0\x9E\xD0\xB1\xD0\xB5\xD0\xB7\xD0\xBE\xD1\x80"   // Обезоружить
                              "\xD1\x83\xD0\xB6\xD0\xB8\xD1\x82\xD1\x8C";
    if (id == "ja_JP") return "\xE6\xAD\xA6\xE8\xA3\x85\xE8\xA7\xA3\xE9\x99\xA4";  // 武装解除
    if (id == "ko_KR") return "\xEB\xAC\xB4\xEC\x9E\xA5 \xED\x95\xB4\xEC\xA0\x9C"; // 무장 해제
    if (id == "zh_CN") return "\xE7\xBC\xB4\xE6\xA2\xB0";                          // 缴械
    return "Disarm"; // en_GB, and fallback for any locale not covered above
}

static int CalculateSuccessChance(Character* actor, Character* target)
{
    if (actor == NULL || target == NULL) return 0;
    if (target->isBeingCarried()) return 0;
    if (target->isDown()) return 100;
    if (IsCharacterSleeping(target)) {
        // A sleeping target carries zero detection risk — perception doesn't
        // factor in at all, and a maxed-out Stealth skill (100) reaches a
        // true 100%, since there's genuinely nothing left to risk.
        float skill = GetStealthSkill(actor);
        int chance  = 10 + (int)(skill * 0.9f);
        chance = (int)(chance * g_cfg.chanceMultiplier);
        if (chance > 100) chance = 100;
        // Floor scales down with the multiplier too (capped at the original
        // 5 for multiplier >= 1.0) so a low chance-multiplier setting can
        // genuinely approach 0% instead of every attempt clamping to the
        // same 5% regardless of how harsh the multiplier is set.
        int floor = (int)(5.0f * g_cfg.chanceMultiplier);
        if (floor > 5) floor = 5;
        if (floor < 0) floor = 0;
        if (chance < floor) chance = floor;

        return chance;
    }
    // Actor is sneaking on an awake target — chance based on stealth vs
    // perception. Deliberately harder than the sleeping case at equal skill
    // (lower base, lower multiplier) since an awake target can react to the
    // attempt even while formally "undetected" — but still reaches 90% at
    // max Stealth against an unperceptive target, so a highly skilled
    // character isn't walled off from ever succeeding reliably.
    if (actor->isStealthMode()) {
        float skill = GetStealthSkill(actor);
        float perception = 0.0f;
        CharStats* ts = target->getStats();
        if (ts != NULL) perception = ts->perception;
        int chance = 5 + (int)(skill * 0.85f) - (int)(perception * 0.3f);
        chance = (int)(chance * g_cfg.chanceMultiplier);
        if (chance > 95) chance = 95;
        int floor = (int)(5.0f * g_cfg.chanceMultiplier);
        if (floor > 5) floor = 5;
        if (floor < 0) floor = 0;
        if (chance < floor) chance = floor;

        // Fold in the same blue/yellow/red sneak-detection eye the game shows
        // on the actor. Yellow (MAYBE) is just a visual warning that detection
        // is being rolled, not an actual stat penalty, so only red (NO = not
        // unseen, i.e. spotted) forces 0% — blue and yellow leave stats as-is.
        if (actor->stealthUnseen == YesNoMaybe::NO) {
            chance = 0;
        }

        return chance;
    }
    if (target->isCrippled()) return 0;
    if (target->getProneState() == PS_CRIPPLED) return 0;
    return 0;
}




// ============================================================================
// CORE DISARM
// ============================================================================
static void DisarmCharacter(Character* actor, Character* target)
{
    if (target == NULL) return;
    if (target->isPlayerCharacter() && !DISARM_ALLOW_DISARM_OWN_SQUAD) return;
    Inventory* inv = target->getInventory();
    if (inv == NULL) return;
    lektor<Item*> weapons;
    inv->getEquippedWeapons(weapons);

    if (weapons.size() == 0) {
        DebugLog("Disarm:target had no equipped weapons at disarm time");
        return;
    }

    // Item::findProperOwner() is the game's own logic for what a dropped/
    // looted item's owner should be — this is what determines whether
    // picking it back up later counts as theft. Previously this hardcoded
    // the target's own individual handle, which force-assigned personal
    // ownership even for targets whose gear wouldn't normally carry any
    // theft risk (e.g. faction-owned equipment with no individual owner) —
    // using the game's own resolver instead means Disarm no longer
    // introduces ownership state that native looting wouldn't have set.
    const hand& properOwner = Item::findProperOwner(target);
    {
        std::string ownerDesc = "invalid/empty";
        if (properOwner) {
            Character* ownerChar = properOwner.getCharacter();
            if (ownerChar != NULL) {
                ownerDesc = "Character '" + ownerChar->displayName + "'";
            } else {
                RootObject* ownerObj = properOwner.getRootObject();
                ownerDesc = (ownerObj != NULL)
                    ? ("RootObject '" + ownerObj->displayName + "'")
                    : ("non-RootObject, type=" + std::to_string((long long)properOwner.type));
            }
        }
        std::string factionDesc = target->hasFaction()
            ? ("'" + target->getFaction()->name + "'")
            : "none";
        DebugLog("Disarm:OWNERDIAG target='" + target->displayName + "'" +
                 " targetFaction=" + factionDesc +
                 " resolvedProperOwner=" + ownerDesc +
                 " properOwnerHand=" + properOwner.toString());
    }
    for (int i = 0; i < (int)weapons.size(); ++i) {
        Item* w = weapons[i];
        if (w == NULL) continue;

        if (w->isCrossbow() == NULL) {
            target->unequipItem(w->inventorySection, w);
        }

        if (g_cfg.destroyInsteadOfDrop) {
            // Deleted outright — no dropped entity exists, so there's
            // nothing to own or to run the crossbow entity fix-up on.
            inv->removeItemAutoDestroy(w, 1);
            continue;
        }

        inv->dropItem(w);
        // allowStolenFlag off means Disarm never assigns ownership at all —
        // an explicit empty hand always leaves the item free to take,
        // regardless of what the target's own faction/ownership would
        // otherwise resolve to.
        w->setProperOwner(g_cfg.allowStolenFlag ? properOwner : hand());

        if (w->isCrossbow() != NULL) {
            XbowDiag d; d.itemHandle = hand(w); d.savedEntity = NULL; d.createdMs = GetTickCount();
            g_xbowDiags.push_back(d);
        }
    }

    if (g_cfg.allowAIRearm) QueueRearmCandidate(target);
}

// ============================================================================
// KO WEAPON DROP — chance-based weapon drop on knockout, scaled by Strength
// and Athletics (weaker characters are more likely to fumble their weapon).
// ============================================================================
static int GetKODropChance(CharStats* stats)
{
    if (stats == NULL) return 0;
    // Starting point, not a researched balance number — deliberately kept
    // tunable via the KO Drop Chance Multiplier slider rather than hardcoded,
    // since the right feel here is something to playtest into, not derive.
    int chance = 55 - (int)(stats->strengthActual() * 0.4f) - (int)(stats->_athletics * 0.2f);
    chance = (int)(chance * g_cfg.koDropChanceMultiplier);
    if (chance > 90) chance = 90;
    if (chance < 5)  chance = 5;
    return chance;
}

static void TryDropWeaponOnKO(Character* target)
{
    if (!g_cfg.modEnabled || !g_cfg.koDropEnabled) return;
    if (target == NULL) return;
    if (target->isPlayerCharacter() && !DISARM_ALLOW_DISARM_OWN_SQUAD) return;

    Inventory* inv = target->getInventory();
    if (inv == NULL) return;
    lektor<Item*> weapons;
    inv->getEquippedWeapons(weapons);
    if (weapons.size() == 0) return;

    // Outside risks the main (melee) weapon; inside risks the secondary
    // (crossbow/sidearm) weapon.
    bool indoors = (target->isIndoors().getBuilding() != NULL);
    Item* candidate = NULL;
    for (int i = 0; i < (int)weapons.size(); ++i) {
        Item* w = weapons[i];
        if (w == NULL) continue;
        bool isCrossbowWeapon = (w->isCrossbow() != NULL);
        if (indoors == isCrossbowWeapon) { candidate = w; break; }
    }
    if (candidate == NULL) return;

    CharStats* stats = target->getStats();
    int chance = GetKODropChance(stats);
    int roll = rand() % 100;
    DebugLog("Disarm:KODROP target='" + target->displayName + "'" +
             " indoors=" + std::string(indoors ? "true" : "false") +
             " weapon='" + candidate->displayName + "'" +
             " chance=" + std::to_string((long long)chance) + " roll=" + std::to_string((long long)roll));
    if (roll >= chance) return;

    // Same drop pattern DisarmCharacter already uses (unequip melee before
    // dropping; crossbows skip unequipItem and instead get the same
    // ProcessCrossbowEntityFix diagnostic entry — both known-working here).
    const hand& properOwner = Item::findProperOwner(target);
    if (candidate->isCrossbow() == NULL) {
        target->unequipItem(candidate->inventorySection, candidate);
    }
    inv->dropItem(candidate);
    candidate->setProperOwner(g_cfg.allowStolenFlag ? properOwner : hand());
    if (candidate->isCrossbow() != NULL) {
        XbowDiag d; d.itemHandle = hand(candidate); d.savedEntity = NULL; d.createdMs = GetTickCount();
        g_xbowDiags.push_back(d);
    }

    DebugLog("Disarm:KO dropped weapon '" + candidate->displayName + "' from '" + target->displayName + "'");

    if (g_cfg.allowAIRearm) QueueRearmCandidate(target);
}

// ============================================================================
// FAIL REACTION — wake sleeping NPC and trigger caught-stealing response
// ============================================================================
static void TriggerCaughtReaction(Character* actor, Character* target)
{
    // Properly eject from bed by passing the actual UseableStuff so the bed
    // object releases its occupant reference (NULL leaves it dangling and the
    // game re-sleeps the NPC on the very next tick).
    UseableStuff* bed = NULL;
    if (target->inSomething == IN_BED && target->inWhat.isValid()) {
        Building* bld = target->inWhat.getBuilding();
        if (bld != NULL) bed = bld->getUseableStuff();
    }
    target->setBedMode(false, bed);
    target->inSomething = IN_NOTHING;
    target->setProneState(PS_NORMAL);
    target->clearAllAIGoals();

    target->rememberCharacter(actor, LT_STOLE_FROM_ME);
    target->rememberCharacter(actor, ST_AGGRESSOR);
    target->rememberCharacter(actor, ST_CRIMINAL);

    // notifyICanSeeYouSneaking fires the "spotted while sneaking" dialogue
    // BEFORE we enter combat — calling attackingYou first suppresses dialogue.
    target->notifyICanSeeYouSneaking(actor, YesNoMaybe(YesNoMaybe::YES), 1.0f);
    target->sendDialogEventOverride(actor, EV_THIEF_CAUGHT_STEALING_FROM_ME, true);

    target->attackingYou(actor, true, true);
    target->attackTarget(actor);
    target->reThinkCurrentAIAction();
}

// ============================================================================
// MOVEMENT QUEUE
// ============================================================================
static void ProcessDisarmQueue()
{
    if (!g_queuedDisarmActive) return;

    Character* actor  = g_queuedActor.getCharacter();
    Character* target = g_queuedTarget.getCharacter();

    if (actor == NULL || target == NULL || target->isDead()) {
        g_queuedDisarmActive = false;
        return;
    }

    // Escape is also how the player closes the native Options window (and
    // any other open menu) — without this check, closing Options mid-attempt
    // silently cancelled whatever Disarm approach was in progress, which is
    // never what the player actually meant by pressing it.
    OptionsWindow* optWin = OptionsWindow::getSingleton();
    bool optionsOpen = (optWin != NULL && optWin->isVisible());
    if (!optionsOpen && (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) {
        DebugLog("Disarm:cancelled by user (Escape)");
        g_queuedDisarmActive = false;
        actor->clearAllAIGoals();
        return;
    }
    if (target->isBeingCarried()) {
        g_queuedDisarmActive = false;
        actor->clearAllAIGoals();
        return;
    }

    bool actorSneaking = actor->isStealthMode();
    bool canDisarm     = target->isDown() || IsCharacterSleeping(target) || actorSneaking;
    if (!canDisarm) {
        DebugLog("Disarm:cancelled (target no longer disarmable)");
        g_queuedDisarmActive = false;
        actor->clearAllAIGoals();
        return;
    }
    if (!actorSneaking &&
        ((target->isCrippled() && !target->isDown()) || target->getProneState() == PS_CRIPPLED)) {
        g_queuedDisarmActive = false;
        actor->clearAllAIGoals();
        return;
    }

    Ogre::Vector3 ap = actor->getPosition();
    Ogre::Vector3 tp = target->getPosition();
    float dx = ap.x - tp.x, dz = ap.z - tp.z;
    float dist = sqrt(dx*dx + dz*dz);
    UpdateVelocityEstimates(ap, tp);

    // Detection state (and therefore chance) can change over the course of a
    // multi-second approach — recompute live rather than trusting the snapshot
    // taken back when the player clicked Disarm, so getting spotted mid-walk
    // actually locks in the 0% roll instead of rolling against a stale value.
    int currentChance = CalculateSuccessChance(actor, target);

    // ---- Distance‑based disarm ----
    if (dist <= DISARM_APPROACH_DIST || dist <= DISARM_FALLBACK_MAX_DIST) {
        bool inRange     = dist <= DISARM_APPROACH_DIST;
        // Already spotted (0% chance) means there's no stealth precision left
        // to gain by waiting out the stagnant-cycle grace period — it's just
        // a dead pause before the inevitable caught reaction. Skip the wait
        // and settle for fallback range immediately in that case.
        bool alreadyCaught = (currentChance == 0);
        bool fallbackHit = (alreadyCaught || g_queuedStagnantCount >= DISARM_STAGNANT_CYCLES)
                            && (dist <= DISARM_FALLBACK_MAX_DIST);

        if (inRange || fallbackHit) {
            int  roll    = rand() % 100;
            bool success = (roll < currentChance);
            DebugLog("Disarm:arrived, dist=" + std::to_string((long long)dist) +
                     " roll=" + std::to_string((long long)roll) +
                     " chance=" + std::to_string((long long)currentChance) +
                     (fallbackHit && !inRange ? " (fallback)" : ""));
            if (success) {
                DisarmCharacter(actor, target);
                CharStats* stats = actor->getStats();
                if (stats != NULL) stats->xpStat_eventBased(STAT_STEALTH, DISARM_STEALTH_XP_GAIN);
            } else if (DISARM_TRIGGER_CAUGHT_ON_FAIL) {
                TriggerCaughtReaction(actor, target);
            }
            g_queuedDisarmActive = false;
            actor->clearAllAIGoals();
            return;
        }
    }

    // ---- Hard timeout (new) ----
    DWORD now = GetTickCount();   // single declaration, used here and later
    if (now - g_queuedStartMs > DISARM_HARD_TIMEOUT_MS && dist <= DISARM_HARD_MAX_DIST) {
        DebugLog("Disarm:hard timeout disarming " + target->displayName +
                 " dist=" + std::to_string((long long)dist));
        int roll = rand() % 100;
        bool success = (roll < currentChance);
        if (success) {
            DisarmCharacter(actor, target);
            CharStats* stats = actor->getStats();
            if (stats != NULL) stats->xpStat_eventBased(STAT_STEALTH, DISARM_STEALTH_XP_GAIN);
        } else if (DISARM_TRIGGER_CAUGHT_ON_FAIL) {
            TriggerCaughtReaction(actor, target);
        }
        g_queuedDisarmActive = false;
        actor->clearAllAIGoals();
        return;
    }

    // ---- Target moving away ----
    // Sampled once per repath interval (not every frame) with a small run
    // requirement — a sneaking actor closes ground slowly enough that a
    // single frame of animation/navmesh jitter can look like a 5% recession,
    // even while the approach is actually working over time.
    if (dist > 60.0f && now - g_queuedLastDistSampleMs > DISARM_REPATH_INTERVAL_MS) {
        if (g_queuedLastDist > 0.0f && dist > g_queuedLastDist * 1.05f) {
            g_queuedMovingAwayCount++;
        } else {
            g_queuedMovingAwayCount = 0;
        }
        g_queuedLastDist         = dist;
        g_queuedLastDistSampleMs = now;

        if (g_queuedMovingAwayCount >= 3) {
            DebugLog("Disarm:cancelled (target moving away)");
            g_queuedDisarmActive = false;
            actor->clearAllAIGoals();
            return;
        }
    }

    // ---- Hard cancel on extreme stagnation ----
    if (g_queuedStagnantCount >= DISARM_STAGNANT_CYCLES * 5) {
        DebugLog("Disarm:cancelled (approach timed out)");
        g_queuedDisarmActive = false;
        actor->clearAllAIGoals();
        return;
    }

    static DWORD lastBeat = 0;
    DWORD beatNow = GetTickCount();
    if (beatNow - lastBeat > 5000) {
        lastBeat = beatNow;
        DebugLog("Disarm:approaching " + target->displayName
                 + " dist=" + std::to_string((long long)dist)
                 + " stagnant=" + std::to_string((long long)g_queuedStagnantCount));
    }

    // ---- Repath / movement ----
    bool inCombat = actor->isInCombatMode(true, true);
    bool intervalElapsed = inCombat || (now - g_queuedLastMoveMs > DISARM_REPATH_INTERVAL_MS);

    if (intervalElapsed) {
        if (g_queuedBestDist < 0.0f || dist < g_queuedBestDist - DISARM_PROGRESS_EPSILON) {
            g_queuedBestDist      = dist;
            g_queuedStagnantCount = 0;
        } else {
            g_queuedStagnantCount++;
        }

        float tdx = tp.x - g_queuedLastOrderX;
        float tdz = tp.z - g_queuedLastOrderZ;
        float targetMoveDist = sqrt(tdx*tdx + tdz*tdz);
        // A stationary target never re-triggers a reorder on its own, so a
        // one-shot kick that got swallowed (e.g. by another mod's movement
        // override) would otherwise leave the actor frozen until the hard
        // cancel. Sustained zero-progress forces a fresh addOrder kick too.
        bool stuckKick = (g_queuedStagnantCount > 0) &&
                          (g_queuedStagnantCount % DISARM_STAGNANT_CYCLES == 0);
        bool needsReorder = !g_queuedOrderIssued || targetMoveDist > 5.0f || inCombat || stuckKick;

        if (needsReorder) {
            // clearAllAIGoals() is a hard reset, not a routine repath step.
            // It used to also fire every frame while inCombat (since that
            // forces this whole block to run every frame) — repeatedly
            // wiping and reissuing the actor's AI goals dozens of times a
            // second on every approach. Only do the hard reset on the two
            // events that actually need it: the very first order, and the
            // periodic stuck-kick recovery. Ordinary continuous re-targeting
            // (including the inCombat case) just redirects via setDestination.
            if (!g_queuedOrderIssued || stuckKick) {
                actor->clearAllAIGoals();
                actor->addOrder(NULL, MOVE_CUS_ORDERED, NULL, false, false, tp);
            } else {
                actor->setDestination(tp, false);
            }
            g_queuedLastOrderX  = tp.x;
            g_queuedLastOrderZ  = tp.z;
            g_queuedOrderIssued = true;
        }

        g_queuedLastMoveMs = now;
    }
}

// ============================================================================
// KICK QUEUE — walk to a loose weapon, then boot it away in the actor's
// facing direction (not the camera's) via a physics impulse.
// ============================================================================
static void ProcessKickQueue()
{
    if (!g_queuedKickActive) return;

    Character* actor = g_queuedKickActor.getCharacter();
    Item*      item  = g_queuedKickItem.getItem();

    if (actor == NULL || item == NULL || !item->onGround() || item->isEquipped) {
        g_queuedKickActive = false;
        return;
    }

    Ogre::Vector3 ap = actor->getPosition();
    Ogre::Vector3 ip = item->getPosition();
    float dx = ap.x - ip.x, dz = ap.z - ip.z;
    float dist = sqrt(dx*dx + dz*dz);

    if (dist <= DISARM_KICK_RANGE) {
        CharMovement* mv = actor->getMovement();
        float fx, fz;
        if (mv != NULL) {
            const Ogre::Vector3& facing = mv->getFacingDirection();
            fx = facing.x; fz = facing.z;
        } else {
            fx = ip.x - ap.x; fz = ip.z - ap.z;
        }
        float flen = sqrt(fx*fx + fz*fz);
        if (flen > 0.0001f) { fx /= flen; fz /= flen; }
        else { fx = 0.0f; fz = 1.0f; }

        // deactivate()+activate() (previous attempt) DID finally move the
        // rendered mesh — a real improvement — but it used dynamicPhysics=
        // true, which spawns the item as a live, falling/tumbling physics
        // body. It lands sideways in whatever orientation gravity leaves it,
        // and — more importantly — stops being hoverable/right-clickable
        // (only the floating name label still worked, since that's driven
        // by logical position, not the physics raycast the pickup cursor
        // and context menu depend on). That points at pickup-eligibility
        // requiring the same settled/static resting state a normal dropped
        // item has, which a live tumble may never cleanly reach.
        //
        // Fix: skip the fall entirely. Snap Y to the real terrain height at
        // the destination (UtilityT::getTerrainHeight — with dynamicPhysics
        // off nothing will drop it down to the ground for us) and keep the
        // item's existing rot (it was already resting upright before the
        // kick), then activate with dynamicPhysics=false so it's placed
        // directly into that resting state instead of being tossed into one.
        float kickDist = g_cfg.kickDistance + (float)(rand() % 1000) / 1000.0f * DISARM_KICK_DISTANCE_VARY;
        Ogre::Vector3 beforePos = item->getPosition();
        Ogre::Vector3 targetPos = beforePos;
        targetPos.x += fx * kickDist;
        targetPos.z += fz * kickDist;

        // EXPERIMENTAL: clamp the kick so it can't pass through a wall/
        // foundation. There is no confirmed collision-group constant for
        // this SDK anywhere in the available headers or reference mod
        // source (grepped RE_Kenshi-master, WASDCombatPlugin, KEP — zero
        // hits) — 0xFFFFFFFF ("match everything") is the common PhysX
        // convention for "don't filter by group" and is the best-founded
        // guess available, but it is NOT verified against a working
        // example. If it under- or over-blocks kicks, this is the first
        // place to revisit.
        Ogre::Vector3 rayStart = beforePos; rayStart.y += 0.5f;
        Ogre::Vector3 rayEnd   = targetPos; rayEnd.y   += 0.5f;
        Ogre::Vector3 hitPos = UtilityT::tracePosOnly(rayStart, rayEnd - rayStart, 0xFFFFFFFFu);
        float hitDx = hitPos.x - rayStart.x, hitDz = hitPos.z - rayStart.z;
        float hitDist = sqrt(hitDx*hitDx + hitDz*hitDz);
        bool obstructed = (hitDist > 0.01f && hitDist < kickDist - 0.25f);
        // Logged unconditionally (not just when obstructed) so we can check
        // the no-hit contract empirically: on an open kick with nothing in
        // the way, hitPos should land at/near rayEnd if tracePosOnly returns
        // the unmodified endpoint on a miss. If hitPos instead reports some
        // other value (e.g. rayStart unchanged, or a NaN/garbage vector) on
        // clearly-unobstructed kicks, that tells us the miss contract is
        // different from assumed and the obstructed check above is unreliable.
        DebugLog("Disarm:KICKRAYDIAG rayStart=(" + FloatToStr(rayStart.x) + "," + FloatToStr(rayStart.z) + ")" +
                 " rayEnd=(" + FloatToStr(rayEnd.x) + "," + FloatToStr(rayEnd.z) + ")" +
                 " hitPos=(" + FloatToStr(hitPos.x) + "," + FloatToStr(hitPos.z) + ")" +
                 " kickDist=" + FloatToStr(kickDist) +
                 " hitDist=" + FloatToStr(hitDist) +
                 " obstructed=" + std::string(obstructed ? "true" : "false"));
        Ogre::Vector3 newPos = targetPos;
        if (obstructed) {
            float clampedDist = hitDist - 0.25f;
            if (clampedDist < 0.0f) clampedDist = 0.0f;
            newPos = beforePos;
            newPos.x += fx * clampedDist;
            newPos.z += fz * clampedDist;
        }

        // getTerrainHeight only knows about raw ground level — it ignores
        // floors, furniture, rocks, etc, which is why the item was clipping
        // halfway into anything sitting above bare terrain at the kicked
        // spot. getFloorHeight (real, declared API) is Kenshi's own
        // "what should something rest on here" query — it accounts for
        // building floors/furniture in addition to terrain, matching what
        // a real physics-settled drop would land on.
        float floorY = UtilityT::getFloorHeight(newPos, true, true);

        // getFloorHeight gives the surface height, but placing the item's
        // raw origin AT that height buries it up to its pivot point if the
        // pivot isn't at the model's base. Originally this used getLocalAabb
        // (the mesh's UNROTATED bounding box) — wrong, because most weapons
        // rest with item->rot far from identity (rotated flat rather than
        // however the mesh was authored upright), so the local Y half-extent
        // doesn't match the actual vertical extent once rotated into world
        // space. That's exactly why shorter weapons clipped worse: the axis
        // that becomes "vertical" after rotation isn't the mesh's local Y
        // axis, so the local-only calc was measuring the wrong dimension.
        // Fix: read the entity's WORLD-space Aabb while it's still at its
        // OLD position, resting correctly with its real, already-applied
        // rotation — that tells us exactly how far below its own origin the
        // visual bottom sits, in world units, with rotation already baked
        // in. Since the kick doesn't change rotation, that same offset
        // applies at the new position too.
        float bottomOffset = 0.0f;
        if (item->physicalEntity != NULL) {
            Ogre::Aabb worldBox = item->physicalEntity->getWorldAabbUpdated();
            float worldMinY = worldBox.mCenter.y - worldBox.mHalfSize.y;
            bottomOffset = beforePos.y - worldMinY;
        }
        newPos.y = floorY + bottomOffset;

        Ogre::Entity* entBefore = item->physicalEntity;
        item->deactivate();
        item->activate(true, newPos, item->rot, true, YesNoMaybe::NO, false);
        Ogre::Entity* entAfter = item->physicalEntity;

        Ogre::Vector3 afterPos = item->getPosition();
        DebugLog("Disarm:KICKDIAG11 kick dist=" + FloatToStr(kickDist) +
                 " before=(" + FloatToStr(beforePos.x) + "," + FloatToStr(beforePos.z) + ")" +
                 " after=(" + FloatToStr(afterPos.x) + "," + FloatToStr(afterPos.z) + "," + FloatToStr(afterPos.y) + ")" +
                 " obstructed=" + std::string(obstructed ? "true" : "false") +
                 " hitDist=" + FloatToStr(hitDist) +
                 " bottomOffset=" + FloatToStr(bottomOffset) +
                 " entBefore=" + std::string(entBefore != NULL ? "valid" : "NULL") +
                 " entAfter=" + std::string(entAfter != NULL ? "valid" : "NULL") +
                 " entChanged=" + std::string(entBefore != entAfter ? "true" : "false") +
                 " onGround=" + std::string(item->onGround() ? "true" : "false"));
        g_queuedKickActive = false;
        actor->clearAllAIGoals();
        return;
    }

    DWORD now = GetTickCount();
    if (now - g_queuedKickStartMs > DISARM_KICK_TIMEOUT_MS) {
        DebugLog("Disarm:kick approach timed out");
        g_queuedKickActive = false;
        actor->clearAllAIGoals();
        return;
    }
}

// ============================================================================
// PER-FRAME SIZE ENFORCEMENT
// ============================================================================
static void EnsureDisarmRowSize()
{
    if (!g_disarmRowActive) return;
    if (g_stretchedParents.empty()) { g_disarmRowActive = false; return; }
    for (size_t i = 0; i < g_stretchedParents.size(); ++i) {
        MyGUI::Widget* w = g_stretchedParents[i].widget;
        if (w == NULL) continue;
        MyGUI::IntSize sz = w->getSize();
        if (sz.height != g_stretchedParents[i].targetHeight)
            w->setSize(MyGUI::IntSize(sz.width, g_stretchedParents[i].targetHeight));
    }
}



// ============================================================================
// CROSSBOW ENTITY FIX — restore physicalEntity cleared by createItemEntityCallback
// ============================================================================
static void ProcessCrossbowEntityFix()
{
    DWORD now = GetTickCount();
    for (size_t i = 0; i < g_xbowDiags.size();) {
        XbowDiag& d = g_xbowDiags[i];
        Item* item = d.itemHandle.getItem();
        if (item == NULL) { g_xbowDiags.erase(g_xbowDiags.begin() + i); continue; }

        // Safety net: if item->getEntity() never comes back non-NULL for some
        // edge case, this entry would otherwise sit here forever, rescanned
        // every single frame — one leftover per crossbow disarm, compounding
        // over a play session into exactly the kind of slow, creeping
        // unresponsiveness repeated disarms were causing.
        if (now - d.createdMs > XBOW_DIAG_TIMEOUT_MS) {
            g_xbowDiags.erase(g_xbowDiags.begin() + i);
            continue;
        }

        char* base = reinterpret_cast<char*>(item);

        if (d.savedEntity != NULL) {
            void* physEnt = *reinterpret_cast<void**>(base + 0x1D0);
            if (physEnt == NULL)
                *reinterpret_cast<void**>(base + 0x1D0) = d.savedEntity;
            d.savedEntity = NULL;
        }

        if (item->getEntity() != NULL) {
            g_xbowDiags.erase(g_xbowDiags.begin() + i);
            continue;
        }
        ++i;
    }
}

// ============================================================================
// REARM QUEUE — force the native FIND_WEAPON order for characters we
// disarmed, instead of leaving it to vanilla's own inconsistent AI goal
// scoring (see the comment on RearmCandidate above).
// ============================================================================
static void ProcessRearmQueue()
{
    if (!g_cfg.allowAIRearm) { g_rearmCandidates.clear(); return; }

    DWORD now = GetTickCount();
    for (size_t i = 0; i < g_rearmCandidates.size();) {
        RearmCandidate& rc = g_rearmCandidates[i];
        Character* c = rc.characterHandle.getCharacter();
        if (c == NULL || c->getCurrentWeapon() != NULL || (now - rc.addedMs) > DISARM_REARM_TIMEOUT_MS) {
            g_rearmCandidates.erase(g_rearmCandidates.begin() + i);
            continue;
        }
        // Only push the order while actually fighting — an unarmed
        // character who's disengaged has no urgent need to go fetch a
        // weapon, and forcing it outside combat would just look strange
        // (walking off mid-conversation, etc). Re-issued periodically
        // rather than every frame so it doesn't fight the character's own
        // in-progress pathing by resetting the order 60x/sec.
        if (c->isInCombatMode(true, true) && (now - rc.lastOrderMs) >= DISARM_REARM_RETRY_MS) {
            c->addOrder(NULL, FIND_WEAPON, NULL, false, false, c->getPosition());
            rc.lastOrderMs = now;
            DebugLog("Disarm:REARMDIAG forcing FIND_WEAPON for '" + c->displayName + "'");
        }
        ++i;
    }
}

// ============================================================================
// MAIN LOOP HOOK
// ============================================================================
void (*GameWorld_mainLoop_orig)(GameWorld*, float);

static void PollForLootWindowKick(); // forward decl, defined in KICK VIA LOOT WINDOW section below

void GameWorld_mainLoop_hook(GameWorld* thisptr, float time)
{
    ProcessDisarmQueue();
    ProcessKickQueue();
    ProcessRearmQueue();
    PollForLootWindowKick();
    GameWorld_mainLoop_orig(thisptr, time);
    EnsureDisarmRowSize();
    ProcessCrossbowEntityFix();
}

// ============================================================================
// UI CLEANUP
// ============================================================================
static void CleanupCustomUI()
{
    g_disarmRowActive = false;
    for (size_t i = 0; i < g_stretchedParents.size(); ++i) {
        MyGUI::Widget* w = g_stretchedParents[i].widget;
        if (w != NULL) {
            MyGUI::IntSize sz = w->getSize();
            w->setSize(MyGUI::IntSize(sz.width, g_stretchedParents[i].originalHeight));
        }
    }
    g_stretchedParents.clear();
    MyGUI::Gui* mygui = MyGUI::Gui::getInstancePtr();
    for (size_t i = 0; i < g_customWidgets.size(); ++i) {
        if (g_customWidgets[i] != NULL)
            mygui->destroyWidget(g_customWidgets[i]);
    }
    g_customWidgets.clear();
}

// ============================================================================
// CLICK HANDLER
// ============================================================================
void OnDisarmClicked(MyGUI::WidgetPtr sender, int left, int top, MyGUI::MouseButton id)
{
    if (id != MyGUI::MouseButton::Left && id != MyGUI::MouseButton::Right) return;
    Character* target = g_disarmTarget.getCharacter();
    if (target == NULL) return;
    Character* actor = NULL;
    if (ou != NULL && ou->player != NULL) {
        actor = ou->player->selectedCharacter.getCharacter();
        if (actor == NULL) actor = ou->player->getAnyPlayerCharacter();
    }
    if (actor == NULL) return;

    if (g_activeMenu != NULL && ContextMenu_show_orig != NULL) {
        CleanupCustomUI();
        ContextMenu_show_orig(g_activeMenu, false, NULL);
    }

    g_queuedStartMs = GetTickCount();
    g_queuedDisarmActive  = false;
    g_queuedLastDist      = -1.0f;
    g_queuedBestDist      = -1.0f;
    g_queuedStagnantCount = 0;
    g_queuedLastDistSampleMs = 0;
    g_queuedMovingAwayCount  = 0;
    g_queuedDisarmActive  = true;
    g_queuedActor         = actor;
    g_queuedTarget        = target;
    g_queuedLastMoveMs    = 0;
    ResetVelocityEstimates();
    actor->clearAllAIGoals();
    actor->addOrder(NULL, MOVE_CUS_ORDERED, NULL, false, false, target->getPosition());
    g_queuedLastOrderX  = target->getPosition().x;
    g_queuedLastOrderZ  = target->getPosition().z;
    g_queuedOrderIssued = true;

    DebugLog("Disarm:queuing approach to " + target->displayName);
}

void OnKickClicked(MyGUI::WidgetPtr sender, int left, int top, MyGUI::MouseButton id)
{
    if (id != MyGUI::MouseButton::Left && id != MyGUI::MouseButton::Right) return;
    Item* item = g_kickTarget.getItem();
    if (item == NULL) return;
    Character* actor = NULL;
    if (ou != NULL && ou->player != NULL) {
        actor = ou->player->selectedCharacter.getCharacter();
        if (actor == NULL) actor = ou->player->getAnyPlayerCharacter();
    }
    if (actor == NULL) return;

    if (g_activeMenu != NULL && ContextMenu_show_orig != NULL) {
        CleanupCustomUI();
        ContextMenu_show_orig(g_activeMenu, false, NULL);
    }

    g_queuedKickStartMs = GetTickCount();
    g_queuedKickActive  = true;
    g_queuedKickActor   = actor;
    g_queuedKickItem    = item->getHandle();
    actor->clearAllAIGoals();
    actor->addOrder(NULL, MOVE_CUS_ORDERED, NULL, false, false, item->getPosition());

    DebugLog("Disarm:queuing kick approach to item");
}

// ============================================================================
// STANDALONE KICK PROMPT
// ============================================================================
// Kenshi's own right-click menu system doesn't support loose Items at all
// (confirmed: ContextMenu::showContextMenu is Character/Building-only, and
// the Loot/Trade window's own content is a generic item list, not a place
// to cleanly inject a single-purpose action button). Rather than keep
// fighting that, Kick gets its own small standalone popup, shown directly on
// Shift+Right-click, bypassing every native menu system entirely.
//
// Uses a plain Widget with "Kenshi_FrameSkin" (the same skin Kenshi's own
// borderless popups use, e.g. Kenshi_CharacterSelectionBox.layout / Kenshi_
// SquadBox.layout — confirmed via those real layout files) instead of
// MyGUI::Window: a Window's title bar always renders a caption placeholder
// ("CAPTION") and a close [X] button whether wanted or not. A plain frame
// has neither, matching how native context menus actually look — no chrome,
// just content — and click-away-to-dismiss is handled manually in
// PlayerInterface_playerControl_hook (see below) since a bare Widget has no
// built-in modal/focus-loss behaviour the way a Window might.
static MyGUI::Widget*  g_kickPromptWindow = NULL;
static MyGUI::TextBox* g_kickPromptTitle  = NULL;
static MyGUI::Button*  g_kickPromptPickupBtn = NULL;
static MyGUI::Colour   g_kickPromptPickupDefaultColour(1.0f, 1.0f, 1.0f);

// Defined further down (near the other PlayerInterface hooks); forward-
// declared here so the Pickup button can call the real, unsuppressed native
// pickup directly — bypassing our own PlayerInterface_pickupItem_hook (which
// only intercepts calls arriving through the ORIGINAL hooked entry point).
extern void (*PlayerInterface_pickupItem_orig)(PlayerInterface*, Item*);

static void CloseKickPrompt()
{
    if (g_kickPromptWindow != NULL) g_kickPromptWindow->setVisible(false);
}

// Matches OnKickClicked/OnDisarmClicked's own convention of accepting either
// mouse button, per the user's request that right-click-release triggers
// the button the same as a normal left click.
static void OnKickPromptConfirmClicked(MyGUI::WidgetPtr sender, int left, int top, MyGUI::MouseButton id)
{
    if (id != MyGUI::MouseButton::Left && id != MyGUI::MouseButton::Right) return;
    CloseKickPrompt();
    OnKickClicked(sender, left, top, id);
}

static void OnKickPromptPickupClicked(MyGUI::WidgetPtr sender, int left, int top, MyGUI::MouseButton id)
{
    if (id != MyGUI::MouseButton::Left && id != MyGUI::MouseButton::Right) return;
    CloseKickPrompt();
    Item* item = g_kickTarget.getItem();
    if (item == NULL || ou == NULL || ou->player == NULL || PlayerInterface_pickupItem_orig == NULL) return;
    PlayerInterface_pickupItem_orig(ou->player, item);
}

// Name header (like an NPC context menu's own name label) + "Pickup" and
// "Kick" buttons below it (Pickup on top, matching the order a player
// naturally reads them in), same skin/style as the Disarm context-menu row.
// Click either (any mouse button) to act, click elsewhere to dismiss.
static void ShowKickPrompt(Item* item, bool isSteal)
{
    MyGUI::Gui* mygui = MyGUI::Gui::getInstancePtr();
    if (mygui == NULL || item == NULL) return;

    if (g_kickPromptWindow == NULL) {
        // Kenshi_FloatingPanelSkin on the "Popup" layer — confirmed via the
        // real Kenshi_ContextMenu.layout, which uses this exact skin/layer
        // pair (Kenshi_FrameSkin/"Window" has no drop shadow; this one does,
        // and Popup renders above regular Window-layer content).
        g_kickPromptWindow = mygui->createWidgetReal<MyGUI::Widget>(
            "Kenshi_FloatingPanelSkin", 0.0f, 0.0f, 1.0f, 1.0f,
            MyGUI::Align::Default, "Popup", "DisarmKickPromptWindow");
        if (g_kickPromptWindow == NULL) return;
        // Roughly matches the native character context menu's own width
        // (~314px observed) instead of our earlier, noticeably narrower box.
        g_kickPromptWindow->setCoord(100, 100, 320, 154);

        g_kickPromptTitle = g_kickPromptWindow->createWidget<MyGUI::TextBox>(
            "Kenshi_TextboxStandardText", MyGUI::IntCoord(12, 10, 296, 28),
            MyGUI::Align::Default, "DisarmKickPromptTitle");
        g_kickPromptTitle->setTextAlign(MyGUI::Align::Center | MyGUI::Align::VCenter);

        // Margin matches the real Kenshi_ContextMenu.layout button row
        // (position_real x=0.0208333 of the panel width — ~7px at our
        // 320px panel width). The native row also reserves a 18.75%-wide
        // "Value" column on the right for its percentage text; our buttons
        // have no such column, so they extend into that space too.
        MyGUI::Button* pickupBtn = g_kickPromptWindow->createWidget<MyGUI::Button>(
            "Kenshi_Button1", MyGUI::IntCoord(7, 42, 306, 44),
            MyGUI::Align::Default, "DisarmKickPromptPickup");
        pickupBtn->setCaption("Pickup");
        pickupBtn->setTextAlign(MyGUI::Align::Center);
        pickupBtn->setNeedMouseFocus(true);
        pickupBtn->eventMouseButtonReleased += MyGUI::newDelegate(OnKickPromptPickupClicked);
        g_kickPromptPickupBtn = pickupBtn;
        // Captured before ever being overridden, so re-showing the prompt on
        // a non-stealable item can restore the skin's real default instead
        // of guessing white and clashing with the Kenshi_Button1 skin.
        g_kickPromptPickupDefaultColour = pickupBtn->getTextColour();

        MyGUI::Button* kickBtn = g_kickPromptWindow->createWidget<MyGUI::Button>(
            "Kenshi_Button1", MyGUI::IntCoord(7, 94, 306, 44),
            MyGUI::Align::Default, "DisarmKickPromptConfirm");
        kickBtn->setCaption("Kick");
        kickBtn->setTextAlign(MyGUI::Align::Center);
        kickBtn->setNeedMouseFocus(true);
        kickBtn->eventMouseButtonReleased += MyGUI::newDelegate(OnKickPromptConfirmClicked);
    }

    if (g_kickPromptTitle != NULL) g_kickPromptTitle->setCaption(item->displayName);
    g_kickTarget = item->getHandle();

    // Matches the game's own steal-vs-pickup distinction rather than
    // re-deriving ownership rules ourselves — isSteal is driven by whether
    // the native cursor was STEAL_CURSOR (see PlayerInterface_playerControl_
    // hook), the same signal Kenshi itself uses to decide this is a theft.
    if (g_kickPromptPickupBtn != NULL) {
        g_kickPromptPickupBtn->setTextColour(isSteal
            ? MyGUI::Colour(0.85f, 0.15f, 0.15f)
            : g_kickPromptPickupDefaultColour);
    }

    // Position at the cursor (like a real context menu) instead of a fixed
    // spot, then let the game's own utility keep it fully on-screen.
    MyGUI::IntPoint mousePos = MyGUI::InputManager::getInstance().getMousePosition();
    g_kickPromptWindow->setPosition(mousePos.left, mousePos.top);
    if (gui != NULL) gui->keepWindownOnScreen(g_kickPromptWindow);

    g_kickPromptWindow->setVisible(true);

    DebugLog("Disarm:showing kick prompt for '" + item->displayName + "'");
}

// ============================================================================
// CONTEXT MENU HOOK
// ============================================================================
// NOTE: this used to also detect a loose-Item target (via contextMenuTarget.
// getItem()) and inject a "Kick" row here, on the theory that Kenshi
// sometimes natively opens this same simple menu for items. Confirmed false:
// ContextMenu::showContextMenu is Character/Building-only — right-clicking a
// loose Item only ever leads to instant pickup or the Loot/Trade window,
// never this menu, even when called directly with an Item RootObject* (goes
// through without crashing but produces no usable content, since the native
// row-population logic has nothing Item-shaped to build from). Kick is only
// reachable via PollForLootWindowKick (loot-window path) — see that section.
void ContextMenu_show_hook(ContextMenu* thisptr, bool on, RootObject* what)
{
    g_activeMenu = thisptr;
    CleanupCustomUI();
    ContextMenu_show_orig(thisptr, on, what);
    if (!on || thisptr == NULL) return;

    ContextMenuGUI* candidates[2] = { thisptr->menuGUI, thisptr->menuGUI2 };
    ContextMenuGUI* gui    = NULL;
    Character*      target = NULL;

    for (int i = 0; i < 2; ++i) {
        ContextMenuGUI* c = candidates[i];
        if (c == NULL || c->optionsList == NULL) continue;
        Character* ch = c->contextMenuTarget.getCharacter();
        if (ch != NULL) { gui = c; target = ch; break; }
    }
    if (target == NULL) {
        for (int i = 0; i < 2; ++i) {
            ContextMenuGUI* c = candidates[i];
            if (c == NULL || c->optionsList == NULL) continue;
            Building* bld = c->contextMenuTarget.getBuilding();
            if (bld == NULL) continue;
            UseableStuff* u = bld->getUseableStuff();
            if (u == NULL) continue;
            Character* occ = u->getOccupant().getCharacter();
            if (occ != NULL) { gui = c; target = occ; break; }
        }
    }

    if (gui == NULL || target == NULL) return;

    // Always correct mMainWidget to the right size for the current menu content.
    // Runs even when Disarm is not applicable so other NPCs don't get a gap.
    // g_mainListDiff is the constant decoration offset (frame/title/padding).
    if (g_mainListDiff >= 0 && gui->mMainWidget != NULL && gui->optionsList != NULL
        && gui->mMainWidget != gui->optionsList) {
        int correctH = gui->optionsList->getSize().height + g_mainListDiff;
        gui->mMainWidget->setSize(
            MyGUI::IntSize(gui->mMainWidget->getSize().width, correctH));
    }

    if (!g_cfg.modEnabled) return;
    if ((target->isPlayerCharacter() && !DISARM_ALLOW_DISARM_OWN_SQUAD) || target->isDead() || target->isBeingCarried()) return;

    Character* actor = NULL;
    if (ou != NULL && ou->player != NULL) {
        actor = ou->player->selectedCharacter.getCharacter();
        if (actor == NULL) actor = ou->player->getAnyPlayerCharacter();
    }

    bool isDown        = target->isDown();
    bool isSleeping    = IsCharacterSleeping(target);
    bool actorSneaking = (actor != NULL && actor->isStealthMode());

    if (!isDown && !isSleeping && !actorSneaking) return;
    // Crippled guard only applies when not in sneak mode
    if (!isSleeping && !actorSneaking) {
        if (target->isCrippled() && !isDown) return;
        if (target->getProneState() == PS_CRIPPLED) return;
    }

    if (actor == NULL) return;
    int chance = CalculateSuccessChance(actor, target);

    Inventory* inv = target->getInventory();
    if (inv == NULL) return;
    lektor<Item*> weapons;
    inv->getEquippedWeapons(weapons);
    if (weapons.size() == 0) return;

    g_disarmTarget = target->getHandle();

    MyGUI::Widget* list = gui->optionsList;
    size_t n = list->getChildCount();
    if (n == 0) return;

    MyGUI::Widget*  lastRow   = list->getChildAt(n - 1);
    MyGUI::IntCoord pc        = lastRow->getCoord();
    int             rowH      = pc.height > 0 ? pc.height : 30;
    int             btnHeight = rowH - DISARM_BTN_HEIGHT_SHRINK;
    if (btnHeight < 1) btnHeight = rowH;
    int             buttonTop = pc.top + rowH;  // flush with row start, no centering gap

    int btnLeft  = pc.left;
    int btnWidth = pc.width;
    if (gui->buttonCoords.width > 0) {
        btnLeft  = pc.left + gui->buttonCoords.left;
        btnWidth = gui->buttonCoords.width;  // no extra, matches other buttons exactly
    }

    // Percentage value column: mirrors the live "Value" child of the game's
    // own Option template (gui->valueCoords). This is populated straight from
    // whichever context-menu skin is actually active, so it automatically
    // matches vanilla (a separate, non-overlapping value box after a shorter
    // button) or a themed skin like Dark UI (a wider button with the value
    // column overlapping it as a right-aligned overlay) without needing to
    // detect any specific mod by name.
    int valLeft  = btnLeft;
    int valWidth = btnWidth;
    if (gui->valueCoords.width > 0) {
        valLeft  = pc.left + gui->valueCoords.left;
        valWidth = gui->valueCoords.width;
    }
    // This is what decides which visual style (overlay vs. separate column)
    // is active.
    bool valOverlapsButton = valLeft < (btnLeft + btnWidth);

    // ---- Squash sibling rows to match ----
    // The game only shrinks a row's own Button to leave room for a Value
    // column when that row actually carries a percentage (native rows like
    // "Loot" or "Stealth KO"). A row with nothing to show there (e.g.
    // "First Aid", "Pick Up") gets rendered at the row's full width instead.
    // Since Disarm is injected as a separate widget rather than a real row,
    // it never told those native siblings to make room — so whenever we're
    // the only percentage-carrying option in this menu, force every sibling
    // row's Button back down to the same short width, exactly like vanilla
    // does automatically when more than one row needs a value column.
    if (!valOverlapsButton && gui->buttonCoords.width > 0) {
        for (size_t i = 0; i < n; ++i) {
            MyGUI::Widget* row = list->getChildAt(i);
            if (row == NULL || row->getChildCount() == 0) continue;
            MyGUI::Widget* rowBtn = row->getChildAt(0);
            if (rowBtn == NULL) continue;
            MyGUI::IntCoord rbc = rowBtn->getCoord();
            if (rbc.left != gui->buttonCoords.left || rbc.width != gui->buttonCoords.width) {
                rowBtn->setCoord(gui->buttonCoords.left, rbc.top, gui->buttonCoords.width, rbc.height);
            }
        }
    }

    float t = chance / 100.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    // Both paths share the same pure, fully-saturated red anchor at 0%
    // (1.0, 0, 0) — full brightness, zero blue (blue+red reads as pink),
    // zero green at the pure-red end (green+red reads as orange). Diagnostic
    // logging confirmed the previous per-path reds (v1's 0.8-capped red,
    // vanilla's literal BadBright) were both correct-as-specified but
    // inherently dim — neither reaches true 1.0 intensity, and red at a
    // given intensity reads as much dimmer than green at that same
    // intensity to the human eye, which is why only red looked like an
    // issue. Each path's green stays exactly as already confirmed correct.
    MyGUI::Colour percentColour;
    if (valOverlapsButton) {
        // Dark UI: same v1 shape, red channel boosted 0.8 -> 1.0. Green
        // stays at the confirmed-good 0.8 ceiling.
        if (t <= 0.5f) {
            float local   = t / 0.5f;
            percentColour = MyGUI::Colour(1.0f, 0.8f * local, 0.0f);
        } else {
            float local   = (t - 0.5f) / 0.5f;
            percentColour = MyGUI::Colour(1.0f * (1.0f - local), 0.8f, 0.0f);
        }
    } else {
        // Vanilla: pure red -> the confirmed-good brightened green.
        const float kRedR = 1.0f, kRedG = 0.0f, kRedB = 0.0f;
        const float kGreenR = 0.03f, kGreenG = 1.0f, kGreenB = 0.0f;       // brightened green
        float pcR = kRedR + (kGreenR - kRedR) * t;
        float pcG = kRedG + (kGreenG - kRedG) * t;
        float pcB = kRedB + (kGreenB - kRedB) * t;
        if (pcR > 1.0f) pcR = 1.0f;
        if (pcG > 1.0f) pcG = 1.0f;
        if (pcB > 1.0f) pcB = 1.0f;
        percentColour = MyGUI::Colour(pcR, pcG, pcB);
    }

    // ---- Determine parent for our buttons ----
    // We add to mMainWidget (NOT optionsList) so the game's rebuild of
    // optionsList never touches our widgets and game buttons are never eaten.
    MyGUI::Widget* btnParent = (gui->mMainWidget != NULL) ? gui->mMainWidget : list;

    // Walk up from list to btnParent accumulating the coordinate offset.
    int absOffX = 0, absOffY = 0;
    for (MyGUI::Widget* cur = list; cur != NULL && cur != btnParent; cur = cur->getParent()) {
        MyGUI::IntCoord cc = cur->getCoord();
        absOffX += cc.left;
        absOffY += cc.top;
    }
    int absButtonTop = absOffY + buttonTop;
    int absBtnLeft   = absOffX + btnLeft;
    int absValLeft   = absOffX + valLeft;

    // ---- "Disarm" button ----
    std::string    btnName = "DisarmBtn_" + std::to_string((long long)g_buttonCounter);
    MyGUI::Button* btn     = btnParent->createWidget<MyGUI::Button>(
        "Kenshi_Button1",
        MyGUI::IntCoord(absBtnLeft, absButtonTop, btnWidth, btnHeight),
        MyGUI::Align::Default, btnName);
    btn->setCaption(GetDisarmLabel());
    btn->setTextAlign(MyGUI::Align::Center);
    btn->setNeedMouseFocus(true);
    btn->eventMouseButtonReleased += MyGUI::newDelegate(OnDisarmClicked);
    g_customWidgets.push_back(btn);

    // ---- Percentage label ----
    std::string valName = "DisarmPct_" + std::to_string((long long)g_buttonCounter);
    ++g_buttonCounter;
    if (valOverlapsButton) {
        // Dark UI: right-aligned to the end of the main Disarm button,
        // pulled in by a margin. (The layout source file's raw fractions
        // say the native value box should sit right at the button's own
        // edge with no inset, but that didn't match what actually rendered
        // in-game, so this empirically-tuned margin is the one confirmed
        // correct — trust the in-game result over the on-paper math here.)
        // 100% is one character wider than every other value ("100%" vs.
        // e.g. "6%"), and needs a slightly smaller margin to land in the
        // same visual spot as the shorter strings.
        int pctMargin = (chance == 100) ? DISARM_PCT_RIGHT_MARGIN_100 : DISARM_PCT_RIGHT_MARGIN;
        int pctBoxWidth = btnWidth - pctMargin;
        if (pctBoxWidth < 1) pctBoxWidth = btnWidth;
        MyGUI::TextBox* valText = btnParent->createWidget<MyGUI::TextBox>(
            "Kenshi_TextboxStandardText",
            MyGUI::IntCoord(absBtnLeft, absButtonTop, pctBoxWidth, btnHeight),
            MyGUI::Align::Default, valName);
        valText->setCaption(std::to_string((long long)chance) + "%");
        valText->setTextAlign(MyGUI::Align::Right | MyGUI::Align::VCenter);
        valText->setTextColour(percentColour);
        valText->setNeedMouseFocus(false);
        g_customWidgets.push_back(valText);
    } else {
        // Vanilla: separate, non-overlapping column via valueCoords, at its
        // natural (unshifted) position.
        MyGUI::TextBox* valText = btnParent->createWidget<MyGUI::TextBox>(
            "Kenshi_TextboxStandardText",
            MyGUI::IntCoord(absValLeft, absButtonTop, valWidth, btnHeight),
            MyGUI::Align::Default, valName);
        valText->setCaption(std::to_string((long long)chance) + "%");
        valText->setTextAlign(MyGUI::Align::Center);
        valText->setTextColour(percentColour);
        valText->setNeedMouseFocus(false);
        g_customWidgets.push_back(valText);
    }

    // ---- Grow only mMainWidget ----
    // Capture decoration offset (mMainWidget.height - optionsList.height) once.
    // The per-show correction above already forced mMainWidget to the correct
    // natural size, so we just read and grow from there.
    if (g_mainListDiff < 0 && btnParent != list)
        g_mainListDiff = btnParent->getSize().height - list->getSize().height;

    int growBy = rowH + 2;
    {
        MyGUI::IntSize sz = btnParent->getSize();
        StretchedWidget sw;
        sw.widget         = btnParent;
        sw.originalHeight = sz.height;
        sw.targetHeight   = sz.height + growBy;
        btnParent->setSize(MyGUI::IntSize(sz.width, sw.targetHeight));
        g_stretchedParents.push_back(sw);
    }


    g_disarmRowActive = true;
    DebugLog("Disarm:Injected row on '" + target->displayName +
             "' window, width=" + std::to_string((long long)btnWidth) +
             ", chance=" + std::to_string((long long)chance));
}

// ============================================================================
// KICK VIA LOOT WINDOW
// ============================================================================
// Hooking ForgottenGUI::showTradeWindow was a dead end — confirmed via
// unconditional logging that it never fires for a standalone loose item at
// all. Re-reading WASDCombatPlugin's source more carefully explains why:
// their own comment says showTradeWindow only covers the "trade" path, and
// there's a separate "non-trade path such as showInventoryNPC" for other
// cases. Their ACTUALLY reliable detection — the one that produces the
// loot_ui_open_suspend_vmode messages we saw in the log — is a per-frame
// POLL of ForgottenGUI::isAnyInventoryWindowOpen(), not any single hook.
// So: poll the same way, and when a window is open, scan the live
// hand->InventoryGUI* map (inventoryWindowsOpen) directly for a loose weapon.
static bool g_kickWindowHandled = false; // avoid re-scanning every frame while the same window stays open

static void PollForLootWindowKick()
{
    // Throttled heartbeat (~once/sec) proving this function is actually being
    // called at all and showing the raw state each time — every previous
    // attempt failed on a *silent* early-return, so nothing here is silent.
    static DWORD s_lastHeartbeatMs = 0;
    DWORD nowMs = GetTickCount();
    bool doHeartbeat = (nowMs - s_lastHeartbeatMs > 1000);

    if (!g_cfg.modEnabled) {
        if (doHeartbeat) { DebugLog("Disarm:KICKDIAG5 poll tick: modEnabled=false"); s_lastHeartbeatMs = nowMs; }
        return;
    }
    if (gui == NULL) {
        if (doHeartbeat) { DebugLog("Disarm:KICKDIAG5 poll tick: gui=NULL"); s_lastHeartbeatMs = nowMs; }
        return;
    }

    bool anyOpen = gui->isAnyInventoryWindowOpen();
    if (doHeartbeat) {
        DebugLog("Disarm:KICKDIAG5 poll tick: anyOpen=" + std::string(anyOpen ? "yes" : "no") +
                 " numOpen=" + std::to_string((long long)gui->getNumOpenInventoryWindows()) +
                 " mapSize=" + std::to_string((long long)gui->inventoryWindowsOpen.size()));
        s_lastHeartbeatMs = nowMs;
    }
    if (!anyOpen) { g_kickWindowHandled = false; return; }
    if (g_kickWindowHandled) return;
    g_kickWindowHandled = true;

    DebugLog("Disarm:KICKDIAG5 window newly open, scanning " +
             std::to_string((long long)gui->inventoryWindowsOpen.size()) + " map entries");

    for (ogre_unordered_map<hand, InventoryGUI*>::type::iterator it = gui->inventoryWindowsOpen.begin();
         it != gui->inventoryWindowsOpen.end(); ++it) {
        const hand&   h      = it->first;
        InventoryGUI* invGui = it->second;
        DebugLog("Disarm:KICKDIAG5 map entry handType=" + std::to_string((long long)h.type) +
                 " handStr=" + h.toString() +
                 " invGuiValid=" + (invGui != NULL ? "yes" : "no") +
                 " winValid=" + ((invGui != NULL && invGui->win != NULL) ? "yes" : "no") +
                 " getItem=" + (h.getItem() != NULL ? "yes" : "no") +
                 " getCharacter=" + (h.getCharacter() != NULL ? "yes" : "no") +
                 " getBuilding=" + (h.getBuilding() != NULL ? "yes" : "no"));
        if (invGui == NULL || invGui->win == NULL) continue;

        // The map key hand isn't the item itself — confirmed via KICKDIAG5
        // (getItem=no, getCharacter=yes) that a loose-item pile is
        // represented as a virtual character-type container. The actual
        // item(s) live inside that container's own Inventory instead.
        Inventory* inv = invGui->getInventory();
        if (inv == NULL) {
            DebugLog("Disarm:KICKDIAG5 window has NULL inventory");
            continue;
        }
        const lektor<Item*>& allItems = inv->getAllItems();
        Item* item = NULL;
        for (int ii = 0; ii < (int)allItems.size(); ++ii) {
            Item* cand = allItems[ii];
            if (cand == NULL) continue;
            bool isWpn     = (cand->isWeapon() != NULL);
            bool equipped  = cand->isEquipped;
            DebugLog("Disarm:KICKDIAG5 inventory item '" + cand->displayName + "'"
                     " isWeapon=" + (isWpn ? "yes" : "no") +
                     " isEquipped=" + (equipped ? "yes" : "no"));
            if (isWpn && !equipped) { item = cand; break; }
        }
        if (item == NULL) continue;

        if (invGui->win->findWidget("DisarmKickBtnInv") != NULL) continue;

        MyGUI::Button* btn = invGui->win->createWidgetReal<MyGUI::Button>(
            "Kenshi_Button1", 0.02f, 0.02f, 0.2f, 0.06f,
            MyGUI::Align::Top | MyGUI::Align::Left, "DisarmKickBtnInv");
        if (btn == NULL) continue;
        btn->setCaption("Kick");
        btn->setTextAlign(MyGUI::Align::Center);
        btn->setNeedMouseFocus(true);
        btn->eventMouseButtonReleased += MyGUI::newDelegate(OnKickClicked);
        g_kickTarget = item->getHandle();

        DebugLog("Disarm:Injected kick button into polled loot window for '" + item->displayName + "'");
    }
}

// ============================================================================
// SHIFT+RIGHT-CLICK DETECTION FOR THE KICK PROMPT
// ============================================================================
// An earlier attempt used this exact same detection (playerControl's
// edge-triggered mRightDown + a hover-target cache from mouseScan) to force
// ContextMenu::showContextMenu open for the clicked Item. That part worked
// reliably — confirmed via log, correctly resolved the right Item on every
// actual click, no spam — but showContextMenu turned out to be Character/
// Building-only and silently did nothing useful for an Item. The detection
// logic itself was never the problem, so it's reused as-is here, just
// pointed at ShowKickPrompt (our own standalone window) instead.
//
// PlayerInterface's OWN mRightDown member (0x2F4) is edge-triggered (true
// for exactly one frame when the right button is first pressed, not held) —
// mirrors the mLeft/mRight (held) vs mLDown/mRDown (edge) convention
// InputHandler itself uses. mouseScan() populates mouseRightTarget, but one
// frame AFTER the click (confirmed via log), too late to read directly
// inside playerControl — so it's cached continuously here instead.
static RootObject* g_lastHoveredTarget = NULL;

void (*PlayerInterface_mouseScan_orig)(PlayerInterface*) = NULL;
void PlayerInterface_mouseScan_hook(PlayerInterface* thisptr)
{
    PlayerInterface_mouseScan_orig(thisptr);
    if (thisptr == NULL) return;
    if (thisptr->mouseRightTarget != NULL) g_lastHoveredTarget = thisptr->mouseRightTarget;
}

// Right-click-and-hold (no Shift needed) also triggers the prompt, once held
// past DISARM_KICK_HOLD_MS. Tracked across frames via press/release edges;
// g_rightHoldTriggered latches true the moment the threshold is crossed for
// THIS press (checked every frame while still held, not just once) and
// resets on release/new-press, so a genuine quick tap still picks up
// normally — only a hold long enough to cross the threshold suppresses it.
#define DISARM_KICK_HOLD_MS 350
static DWORD g_rightHoldStartMs  = 0;
static bool  g_rightHoldTriggered = false;

// The native right-click (Shift-modified or held) still queued a normal
// "walk over and pick up" order alongside our own prompt — we only ever
// added the prompt, never suppressed the native action that also runs off
// the same click. Rather than skip playerControl entirely (risky: it's the
// broad per-frame input dispatcher for movement/camera/everything, not just
// right-click), block only this one specific action.
void (*PlayerInterface_pickupItem_orig)(PlayerInterface*, Item*) = NULL;
void PlayerInterface_pickupItem_hook(PlayerInterface* thisptr, Item* item)
{
    bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (g_cfg.modEnabled && g_cfg.kickEnabled && (shiftHeld || g_rightHoldTriggered)) {
        DebugLog("Disarm:suppressed native pickup (" +
                 std::string(shiftHeld ? "Shift held" : "hold-triggered") + ") for '" +
                 (item != NULL ? item->displayName : std::string("?")) + "'");
        return;
    }

    // Vanilla requires holding Alt to pick up an item that would count as
    // theft (STEAL_CURSOR) via a plain click — a deliberate safety net
    // against accidental stealing. This hook only ever sees calls arriving
    // through the native quick-click path: our own popup's Pickup button
    // calls PlayerInterface_pickupItem_orig directly (see
    // OnKickPromptPickupClicked), bypassing this hook entirely, which is
    // exactly right — deliberately opening the popup via Shift/hold is
    // itself the "I mean to do this" action that should bypass the Alt
    // gate, the same way it already works for the native context menu.
    bool altHeld = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    if (g_cfg.modEnabled && !altHeld && gui != NULL && gui->currentCursor == STEAL_CURSOR) {
        DebugLog("Disarm:suppressed native pickup (steal without Alt held) for '" +
                 (item != NULL ? item->displayName : std::string("?")) + "'");
        return;
    }

    PlayerInterface_pickupItem_orig(thisptr, item);
}

void (*PlayerInterface_playerControl_orig)(PlayerInterface*, InputHandler&) = NULL;
void PlayerInterface_playerControl_hook(PlayerInterface* thisptr, InputHandler& key)
{
    PlayerInterface_playerControl_orig(thisptr, key);

    if (thisptr == NULL) return;

    // Click-away-to-dismiss, same as any native menu: any fresh left or
    // right click landing outside the popup closes it without acting.
    if (g_kickPromptWindow != NULL && g_kickPromptWindow->getVisible()) {
        if ((thisptr->mLeftDown || thisptr->mRightDown) &&
            (gui == NULL || !gui->widgetHasMouse(g_kickPromptWindow))) {
            CloseKickPrompt();
        }
    }

    if (!g_cfg.modEnabled || !g_cfg.kickEnabled) return;

    // Track the current right-click hold, independent of Shift.
    if (thisptr->mRightDown) { g_rightHoldStartMs = GetTickCount(); g_rightHoldTriggered = false; }
    if (thisptr->mRightUp)   { g_rightHoldStartMs = 0;              g_rightHoldTriggered = false; }

    bool shiftClick = thisptr->mRightDown && (GetAsyncKeyState(VK_SHIFT) & 0x8000);
    bool holdCrossed = (!g_rightHoldTriggered && g_rightHoldStartMs != 0 && key.mRight &&
                         (GetTickCount() - g_rightHoldStartMs) >= DISARM_KICK_HOLD_MS);
    if (!shiftClick && !holdCrossed) return;

    if (g_lastHoveredTarget == NULL) return;
    // Same "bag icon" the player sees confirming a valid pickup target —
    // gates our own detection on the game's own agreement, since the
    // underlying raycast is native and its precise hit-area (label vs full
    // model) isn't something we control. STEAL_CURSOR is the same native
    // signal but for items that would count as theft to take — previously
    // only PICKUP_ITEM_CURSOR was accepted here, so hovering a stealable
    // item never triggered the prompt at all.
    bool isSteal = (gui != NULL && gui->currentCursor == STEAL_CURSOR);
    if (gui == NULL || (gui->currentCursor != PICKUP_ITEM_CURSOR && !isSteal)) return;

    hand h(g_lastHoveredTarget);
    Item* item = h.getItem();
    if (item == NULL) return;

    bool isWpn    = (item->isWeapon() != NULL);
    bool onGround = item->onGround();
    bool equipped = item->isEquipped;
    if (!isWpn || !onGround || equipped) return;

    if (holdCrossed) g_rightHoldTriggered = true; // latch so pickupItem stays suppressed and we don't re-show every frame

    ShowKickPrompt(item, isSteal);
}

void PlayerInterface_addOrderSelectedCharacters_hook(
    PlayerInterface* thisptr, Building* destinationIndoors, TaskType task,
    RootObject* subject, bool shift, bool addDontClear, const Ogre::Vector3& location)
{
    PlayerInterface_addOrderSelectedCharacters_orig(
        thisptr, destinationIndoors, task, subject, shift, addDontClear, location);

    if (g_queuedDisarmActive) {
        Character* queuedActor = g_queuedActor.getCharacter();
        Character* primarySelected = thisptr->selectedCharacter.getCharacter();
        if (queuedActor != NULL && primarySelected == queuedActor) {
            // Our own kickoff/repath addOrder calls can echo back into this
            // same entry point, and the delay before that echo arrives isn't
            // fixed — it grows the more Disarm has been used this session, so
            // a timing-based grace window can never reliably outlast it.
            // Compare content instead: if this order's destination matches
            // the one we ourselves last issued, it's our own echo regardless
            // of how long it took to arrive. Only a genuinely different
            // destination means the player actually gave a new order.
            float ddx = location.x - g_queuedLastOrderX;
            float ddz = location.z - g_queuedLastOrderZ;
            bool matchesOurOwnOrder = (task == MOVE_CUS_ORDERED) && (ddx*ddx + ddz*ddz) < 4.0f;
            if (!matchesOurOwnOrder) {
                DebugLog("Disarm:cancelled by player order");
                g_queuedDisarmActive = false;
                queuedActor->clearAllAIGoals();
            }
        }
    }
}

// ============================================================================
// CROSSBOW ENTITY FIX
// ============================================================================

// When not equipped, skip the Crossbow-specific equipping callback so it
// doesn't attempt GunClass setup with no character attachment point.
void Crossbow_createEntityEquip_hook(Crossbow* thisptr, Ogre::Entity* ent, Ogre::SceneNode* node)
{
    if (!thisptr->isEquipped) {
        static_cast<Item*>(thisptr)->_NV_createItemEntityCallback_Equipping(ent, node);
        return;
    }
    Crossbow_createEntityEquip_orig(thisptr, ent, node);
}

// itemEntityCreated correctly sets physicalEntity, but createItemEntityCallback
// zeroes it again afterward for dropped crossbows. Save it here so
// ProcessCrossbowEntityFix can restore it on the next frame.
void Item_itemEntityCreated_hook(Item* thisptr, Ogre::Entity* ent)
{
    Item_itemEntityCreated_orig(thisptr, ent);
    if (thisptr->isCrossbow() != NULL && !thisptr->isEquipped) {
        char* base = reinterpret_cast<char*>(thisptr);
        void* physEnt = *reinterpret_cast<void**>(base + 0x1D0);
        if (physEnt != NULL) {
            for (size_t j = 0; j < g_xbowDiags.size(); ++j) {
                if (g_xbowDiags[j].itemHandle.getItem() == thisptr) {
                    g_xbowDiags[j].savedEntity = physEnt;
                    break;
                }
            }
        }
    }
}

// ============================================================================
// KO HOOK — trigger the chance-based weapon drop on knockout
// ============================================================================
// setProneState is virtual, so it must be hooked via its non-virtual _NV_
// trampoline (the vtable-thunk-vs-GetRealAddress issue established earlier
// with Crossbow's own equip callback above) — calling GetRealAddress on the
// virtual overload directly would hit an assertion.
void (*Character_setProneState_orig)(Character*, ProneState) = NULL;
void Character_setProneState_hook(Character* thisptr, ProneState p)
{
    bool wasKO = (thisptr != NULL && thisptr->getProneState() == PS_KO);
    Character_setProneState_orig(thisptr, p);
    if (thisptr != NULL && p == PS_KO && !wasKO) {
        TryDropWeaponOnKO(thisptr);
    }
}

// ============================================================================
// OPTIONS TAB
// ============================================================================
// Two earlier approaches both failed in-game:
//  1. thisptr->tabs->addItem("DISARM") with a hand-built MyGUI::TabItem full
//     of manually-created TextBox/Button widgets -> crashed on closing
//     Options.
//  2. A button injected onto whatever tab happens to be last, opening a
//     separate standalone MyGUI::Window -> never crashed, but that "last
//     tab" turned out to be Emkejs-Mod-Core's own dynamically-redrawn "MOD
//     HUB" panel, which kept drawing over anything placed on it.
//
// The actual fix, found by reading KenshiExtensionPlugin's source
// (github.com/Lucius64/KenshiExtensionPlugin, kep-core/src/config_manager.cpp):
// it calls the exact same win->tabs->insertItemAt(...) that was blamed for
// the crash, and ships fine (visibly working, confirmed in-game). The real
// difference is HOW the tab's content is built: instead of raw MyGUI
// widgets, KEP populates its tab with a native DatapanelGUI (via
// ForgottenGUI::createDatapanel), the same widget system Kenshi's own
// General/Gameplay/Graphics/etc. tabs use internally. That's presumably why
// it survives Options closing cleanly — it's built and torn down through the
// same native lifecycle as every other tab, not a bolted-on side widget.
// Settings are bound directly to g_cfg's own fields via pointer
// (setLineCheckbox(bool*), setLineSliderEditable(float*)), so Kenshi's
// native panel writes into g_cfg itself on every interaction; no manual
// click handlers or event delegates needed at all.
static DatapanelGUI* g_disarmPanel = NULL;

void (*OptionsWindow_create_orig)(OptionsWindow*) = NULL;
void OptionsWindow_create_hook(OptionsWindow* thisptr)
{
    OptionsWindow_create_orig(thisptr);
    if (thisptr == NULL || thisptr->tabs == NULL) return;

    // NOTE: no "already built" guard here, deliberately. Log evidence shows
    // OptionsWindow::create() fires on EVERY Options open, not once per game
    // session (WASDCombatPlugin's own "controls_menu_section_added" marker
    // fired twice across two separate Options opens in the same session) —
    // meaning the whole tab strip gets torn down and rebuilt from scratch
    // each time. A static "only build once" guard (an earlier version of
    // this code had one) silently broke on the second Options open: the
    // fresh, empty tab strip had nothing in it, but the guard prevented us
    // from ever re-inserting our tab, so DISARM just vanished. KEP's own
    // ConfigManager::create() has no such guard either, for the same reason.

    // Same conservative insertion point KEP itself uses: right after
    // Controls/KeyConfig, before Mods, rather than appended at the end —
    // that way we never become "the last tab" and never displace whatever
    // other mods (RE_Kenshi, Emkejs) are relying on that position.
    size_t tabCount = thisptr->tabs->getItemCount();
    size_t index = (tabCount < 5) ? tabCount : 5;
    MyGUI::TabItem* tab = thisptr->tabs->insertItemAt(index, "DISARM");
    if (tab == NULL) {
        ErrorLog("Disarm:options tab creation failed");
        return;
    }

    g_disarmPanel = gui->createDatapanel("disarm_options", tab, true);
    if (g_disarmPanel == NULL) {
        ErrorLog("Disarm:datapanel creation failed");
        return;
    }

    // Category numbers aren't local to our own panel — colliding with a
    // category another tab's DatapanelGUI already uses cross-contaminates
    // content (this was the actual cause of "doubled"/oversized widgets on
    // first open and the whole tab vanishing after Options was closed and
    // reopened). Scan every existing tab's DatapanelGUI::currentCategory and
    // pick a number guaranteed not to collide, same algorithm KEP itself
    // uses (kep-core/src/config_manager.cpp).
    int category = 0x50;
    int maxCat = 0;
    bool collision = false;
    size_t newTabCount = thisptr->tabs->getItemCount();
    for (size_t i = 0; i < newTabCount; ++i) {
        DatapanelGUI** panelPtr = thisptr->tabs->getItemDataAt<DatapanelGUI*>(i, false);
        if (panelPtr == NULL || *panelPtr == NULL) continue;
        int cat = (*panelPtr)->currentCategory;
        if (cat > maxCat) maxCat = cat;
        if (cat == category) collision = true;
    }
    if (collision) category = maxCat + 1;

    g_disarmPanel->changeCategory(category);
    // setLineSpacing takes "lines per screen", not a pixel value — a lower
    // number scales EVERY row (including checkbox/slider width) up to fill
    // the same space with fewer of them, which is what caused the massive
    // oversized buttons. 25.0f matches KEP's own value and produces rows
    // sized the same as the vanilla tabs.
    g_disarmPanel->setLineSpacing(25.0f);

    // Deliberately kept to just the settings an average player can reason
    // about. Approach/fallback distances, timing, XP gain, own-squad, and
    // caught-on-fail are tuning internals (see DISARM_* constants near the
    // top of the file) rather than player-facing options.
    g_disarmPanel->setLineCheckbox("Enable Disarm", &g_cfg.modEnabled, category);
    g_disarmPanel->setLineSliderEditable("Chance Multiplier", category, true, 0.1f, 3.0f, &g_cfg.chanceMultiplier);
    g_disarmPanel->setLineCheckbox("Allow Stolen Flag", &g_cfg.allowStolenFlag, category);
    g_disarmPanel->setLineCheckbox("Destroy Instead Of Drop", &g_cfg.destroyInsteadOfDrop, category);
    g_disarmPanel->setLineCheckbox("Enable Kick", &g_cfg.kickEnabled, category);
    g_disarmPanel->setLineSliderEditable("Kick Distance", category, true, 2.0f, 40.0f, &g_cfg.kickDistance);
    g_disarmPanel->setLineCheckbox("Allow AI Rearm", &g_cfg.allowAIRearm, category);
    g_disarmPanel->setLineCheckbox("Enable KO Weapon Drop", &g_cfg.koDropEnabled, category);
    g_disarmPanel->setLineSliderEditable("KO Drop Chance Multiplier", category, true, 0.1f, 3.0f, &g_cfg.koDropChanceMultiplier);

    // A freshly inserted tab defaults to visible, so its content renders on
    // top of whatever tab is actually selected (this was the "menus over
    // menus" overlap on General/Gameplay). KEP does the same immediately
    // after creating its own tab — the TabControl's own selection logic
    // takes over showing/hiding it correctly once it's a real registered tab.
    tab->setVisible(false);
    thisptr->tabs->setItemData(tab, g_disarmPanel);
    DebugLog("Disarm:options tab created");
}

// Kenshi's own native settings lines write straight into g_cfg's fields as
// the player interacts with them (bound by pointer above), so all that's
// left to do here is persist those live values to disk, on the same native
// "Save" action the vanilla tabs use.
void (*OptionsWindow_saveOptions_orig)(OptionsWindow*) = NULL;
void OptionsWindow_saveOptions_hook(OptionsWindow* thisptr)
{
    OptionsWindow_saveOptions_orig(thisptr);
    SaveDisarmSettings();
}

// ============================================================================
// PLUGIN ENTRY
// ============================================================================
__declspec(dllexport) void startPlugin()
{
    DebugLog("Disarm:startPlugin() called");
    LoadDisarmSettings();
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&GameWorld::_NV_mainLoop_GPUSensitiveStuff),
            &GameWorld_mainLoop_hook, &GameWorld_mainLoop_orig))
        ErrorLog("Disarm:main loop hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&ContextMenu::showContextMenu),
            &ContextMenu_show_hook, &ContextMenu_show_orig))
        ErrorLog("Disarm:context menu hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&PlayerInterface::addOrderSelectedCharacters),
            &PlayerInterface_addOrderSelectedCharacters_hook, &PlayerInterface_addOrderSelectedCharacters_orig))
            ErrorLog("Disarm:player order hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&Crossbow::_NV_createItemEntityCallback_Equipping),
            &Crossbow_createEntityEquip_hook, &Crossbow_createEntityEquip_orig))
        ErrorLog("Disarm:crossbow entity callback hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&Item::_NV_itemEntityCreated),
            &Item_itemEntityCreated_hook, &Item_itemEntityCreated_orig))
        ErrorLog("Disarm:itemEntityCreated hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&OptionsWindow::create),
            &OptionsWindow_create_hook, &OptionsWindow_create_orig))
        ErrorLog("Disarm:options window create hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&OptionsWindow::saveOptions),
            &OptionsWindow_saveOptions_hook, &OptionsWindow_saveOptions_orig))
        ErrorLog("Disarm:options window saveOptions hook failed");
    // No hook needed for Kick's loot-window button: it's injected by polling
    // ForgottenGUI::isAnyInventoryWindowOpen() from GameWorld_mainLoop_hook
    // (see PollForLootWindowKick), the same reliable detection mechanism
    // WASDCombatPlugin itself uses (confirmed via its own source).
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&PlayerInterface::playerControl),
            &PlayerInterface_playerControl_hook, &PlayerInterface_playerControl_orig))
        ErrorLog("Disarm:playerControl hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&PlayerInterface::mouseScan),
            &PlayerInterface_mouseScan_hook, &PlayerInterface_mouseScan_orig))
        ErrorLog("Disarm:mouseScan hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&PlayerInterface::pickupItem),
            &PlayerInterface_pickupItem_hook, &PlayerInterface_pickupItem_orig))
        ErrorLog("Disarm:pickupItem hook failed");
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&Character::_NV_setProneState),
            &Character_setProneState_hook, &Character_setProneState_orig))
        ErrorLog("Disarm:setProneState hook failed");

    DebugLog("Disarm:hooks installed");
}
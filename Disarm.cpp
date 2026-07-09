// DisarmTool
#include <Debug.h>
#include <kenshi/Globals.h>
#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/StateBroadcastData.h>
#include <kenshi/Inventory.h>
#include <kenshi/Item.h>
#include <kenshi/Gear.h>
#include <kenshi/util/lektor.h>
#include <kenshi/InputHandler.h>
#include <kenshi/CharStats.h>
#include <kenshi/LocaleInfo.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_Widget.h>
#include <mygui/MyGUI_Delegate.h>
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
#include <algorithm>
#include <cctype>
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <cmath>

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
#define DISARM_APPROACH_DIST      18.0f
#define DISARM_FALLBACK_MAX_DIST  28.0f
#define DISARM_STAGNANT_CYCLES    10
#define DISARM_PROGRESS_EPSILON   0.5f
#define DISARM_REPATH_INTERVAL_MS 300
#define DISARM_BTN_WIDTH_EXTRA    3
#define DISARM_BTN_HEIGHT_SHRINK  3
#define DISARM_PCT_RIGHT_MARGIN       13
#define DISARM_PCT_RIGHT_MARGIN_100   12
#define DISARM_HARD_TIMEOUT_MS    5000
#define DISARM_HARD_MAX_DIST      30.0f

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
        if (chance > 100) chance = 100;
        if (chance <  5)  chance =  5;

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
        if (chance > 95) chance = 95;
        if (chance <  5) chance =  5;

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
    if (target == NULL || target->isPlayerCharacter()) return;
    Inventory* inv = target->getInventory();
    if (inv == NULL) return;
    lektor<Item*> weapons;
    inv->getEquippedWeapons(weapons);

    if (weapons.size() == 0) {
        DebugLog("Disarm:target had no equipped weapons at disarm time");
        return;
    }

    hand h = target->getHandle();
    for (int i = 0; i < (int)weapons.size(); ++i) {
        Item* w = weapons[i];
        if (w == NULL) continue;

        if (w->isCrossbow() == NULL) {
            target->unequipItem(w->inventorySection, w);
        }
        inv->dropItem(w);
        w->setProperOwner(h);

        if (w->isCrossbow() != NULL) {
            XbowDiag d; d.itemHandle = hand(w); d.savedEntity = NULL; d.createdMs = GetTickCount();
            g_xbowDiags.push_back(d);
        }
    }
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

    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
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
                if (stats != NULL) stats->xpStat_eventBased(STAT_STEALTH, 15.0f);
            } else {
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
            if (stats != NULL) stats->xpStat_eventBased(STAT_STEALTH, 15.0f);
        } else {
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
// MAIN LOOP HOOK
// ============================================================================
void (*GameWorld_mainLoop_orig)(GameWorld*, float);
void GameWorld_mainLoop_hook(GameWorld* thisptr, float time)
{
    ProcessDisarmQueue();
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

// ============================================================================
// CONTEXT MENU HOOK
// ============================================================================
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

    if (target->isPlayerCharacter() || target->isDead() || target->isBeingCarried()) return;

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
// PLUGIN ENTRY
// ============================================================================
__declspec(dllexport) void startPlugin()
{
    DebugLog("Disarm:startPlugin() called");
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

    DebugLog("Disarm:hooks installed");
}
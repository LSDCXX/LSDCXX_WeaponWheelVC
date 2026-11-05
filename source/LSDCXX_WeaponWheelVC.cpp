// LSDCXX_WeaponWheelVC — GTA Vice City weapon wheel ASI (Plugin-SDK)

#include <plugin.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>

#include <CFont.h>
#include <CHud.h>
#include <CCamera.h>
#include <CCutsceneMgr.h>
#include <CMenuManager.h>
#include <CMouseControllerState.h>
#include <CPad.h>
#include <CPed.h>
#include <CPlayerInfo.h>
#include <CPlayerPed.h>
#include <CSprite2d.h>
#include <CTimer.h>
#include <CTxdStore.h>
#include <CWeapon.h>
#include <eWeaponType.h>
#include <common.h>
#include <RenderWare.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_THREAD_LOCALS
#define STBI_ONLY_PNG
#include "../third_party/stb/stb_image.h"

#include "../third_party/IniReader/IniReader.h"

// GInput integration — talk to the Vice City build of GInput (GInputVC.asi).
// GINPUT_COMPILE_VC_VERSION must be defined *before* the API header is included.
#define GINPUT_COMPILE_VC_VERSION
#include "../third_party/GInputAPI/GInputAPI.h"

using namespace plugin;

// ---------------------------------------------------------------------------
// Settings & Constants
// ---------------------------------------------------------------------------
struct Settings {
    int primaryKey = 'Q';
    int secondaryKey = 0;
    int enableSlowMotion = 1;
    float slowMotionSpeed = 0.15f;
    int invertMouseVertical = 0;
    int skipEmptySlots = 1;
    int allowInVehicle = 0;
    int showAmmo = 1;
    int showWeaponName = 1;
    int disableVanillaCycle = 1;
    int disableVanillaWeaponSwitch = 1;
    int enableBackgroundBlur = 1;
    int removeDepletedWeapons = 1;
    int enableGamepad = 1;
    int gamepadControlsSet = 0;
    int gamepadOpenButton = 0;
    int gamepadInvertVertical = 0;
    int gamepadDPadStep = 1;
    float gamepadDeadzone = 0.25f;
    float wheelRadius = 280.0f;
    float wheelInnerRadius = 110.0f;
    float selectDeadzone = 30.0f;
    float iconScale = 1.0f;
    int iconFilter = 1;              // 0 = nearest (crisp/sharp), 1 = linear (smooth)
    float ringFeather = 1.6f;        // anti-aliasing width of every wheel edge, in 1080p units
};

static Settings gSettings;

static bool gWheelOpen = false;
static bool gWheelHeld = false;
static float gAimX = 0.0f;
static float gAimY = 0.0f;
static int gSelectedSlot = 0;
static int gOpenSlot = 0;
static float gSavedTimeScale = 1.0f;
static bool gSlowMotionActive = false;
static float gSavedMouseAccelH = 0.0f;
static float gSavedMouseAccelV = 0.0f;
static bool gMouseAccelLocked = false;

// Gamepad (GInput / DirectInput pad) state
static bool gPadAimActive = false;
static float gPadAimX = 0.0f;
static float gPadAimY = 0.0f;
static bool gPadStepUp = false;
static bool gPadStepDown = false;
static IGInputPad* gGInputPad = nullptr;
static int gGamepadControlsSet = 0;   // 0 = unknown / not detected
static bool gGamepadInitDone = false;
static int gGamepadDetectTries = 0;
// Frames during which the pad opener is ignored after a mouse-wheel notch.
static int gPadOpenBlockFrames = 0;

static void LoadWeaponIcons();
static void FreeWeaponIcons();

static constexpr int MAX_SLOTS = 10;
static constexpr int MAX_WEAPON_TYPE = 36;

struct SlotInfo {
    int slot;
    eWeaponType type;
    unsigned int ammo;
    bool hasWeapon;
};

// Own icon sprites loaded from PNGs
static CSprite2d gWeaponIcons[MAX_WEAPON_TYPE + 1];
static bool gIconsTried = false;
static bool gIconsReady = false;

// 动态武器名称数组（纯 INI 控制，无硬编码）
static std::wstring gWeaponNames[MAX_WEAPON_TYPE + 1];

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
// A cutscene (or any scripted control lock) must never let the wheel open: it
// freezes time and would drag the player's weapon out of the cutscene.
static bool IsCutsceneActive()
{
    // CPad::DisablePlayerControls is a field of the pad structure, so it is valid
    // on every supported build without a hardcoded global address.
    if (Pads[0].DisablePlayerControls != 0)
        return true;

    // CCutsceneMgr::ms_running is the canonical flag, but Plugin-SDK only
    // reversed its address for 1.0 EN - reading it on other builds would touch
    // an unmapped global, so it is only consulted there.
    if (GetGameVersion() == GAME_10EN && CCutsceneMgr::ms_running)
        return true;

    return false;
}

static bool IsGameplayAllowed()
{
    if (FrontEndMenuManager.m_bMenuActive)
        return false;
    if (CTimer::m_UserPause || CTimer::m_CodePause)
        return false;
    if (IsCutsceneActive())
        return false;
    return true;
}

static bool IsPlayerValidForWheel()
{
    CPlayerPed* player = FindPlayerPed();
    if (!player)
        return false;
    if (player->m_ePedState == PEDSTATE_DIE || player->m_ePedState == PEDSTATE_DEAD)
        return false;
    if (player->m_fHealth <= 0.0f)
        return false;
    if (FindPlayerVehicle() && !gSettings.allowInVehicle)
        return false;
    return true;
}

static const wchar_t* GetWeaponDisplayName(eWeaponType type)
{
    if (static_cast<unsigned int>(type) > MAX_WEAPON_TYPE)
        return L"";
    return gWeaponNames[type].c_str();
}

// Melee weapons legitimately carry no ammo, so they must never be treated as empty.
static bool IsMeleeWeaponType(eWeaponType type)
{
    return type >= WEAPONTYPE_BRASSKNUCKLE && type <= WEAPONTYPE_CHAINSAW; // 1 .. 11
}

// Detonator / camera sit in slot 9 and also work without ammo.
static bool IsSpecialToolType(eWeaponType type)
{
    return type == WEAPONTYPE_DETONATOR || type == WEAPONTYPE_CAMERA;     // 34, 36
}

static bool WeaponHasAmmo(const CWeapon& weapon)
{
    return weapon.m_nAmmoTotal > 0 || weapon.m_nAmmoInClip > 0;
}

// True when the slot holds something the player can actually use right now.
// A firearm that has run dry is *not* usable — that is what used to keep empty
// guns selectable in the wheel and glued to the player.
static bool IsSlotUsable(const CWeapon& weapon)
{
    const eWeaponType type = weapon.m_eWeaponType;

    if (type == WEAPONTYPE_UNARMED)
        return false;
    if (static_cast<unsigned int>(type) > MAX_WEAPON_TYPE)
        return false;
    // Projectile warheads / vehicle cannon are never real inventory entries.
    if (type == WEAPONTYPE_ROCKET || type == WEAPONTYPE_HELICANNON)
        return false;
    if (IsMeleeWeaponType(type) || IsSpecialToolType(type))
        return true;

    return WeaponHasAmmo(weapon);
}

// Drop weapons the player has run out of ammo for, exactly like the vanilla game
// does when the last round leaves the magazine. Without this the slot keeps its
// weapon type at 0 ammo and the gun stays in the player's hands forever.
static void RemoveDepletedWeapons()
{
    CPlayerPed* player = FindPlayerPed();
    if (!player)
        return;

    bool currentWasRemoved = false;

    for (int slot = 1; slot < MAX_SLOTS; ++slot) {
        CWeapon& weapon = player->m_aWeapons[slot];
        const eWeaponType type = weapon.m_eWeaponType;

        if (type == WEAPONTYPE_UNARMED)
            continue;
        if (static_cast<unsigned int>(type) > MAX_WEAPON_TYPE)
            continue;
        if (IsMeleeWeaponType(type) || IsSpecialToolType(type))
            continue;
        if (type == WEAPONTYPE_ROCKET || type == WEAPONTYPE_HELICANNON)
            continue;
        if (WeaponHasAmmo(weapon))
            continue;

        weapon.m_eWeaponType = WEAPONTYPE_UNARMED;
        weapon.m_eWeaponState = WEAPONSTATE_READY;
        weapon.m_nAmmoInClip = 0;
        weapon.m_nAmmoTotal = 0;
        weapon.m_nNextShotTime = 0;

        if (slot == player->m_nCurrentWeapon)
            currentWasRemoved = true;
    }

    if (currentWasRemoved) {
        // Fall back to the strongest weapon still in the inventory (0 = fists) and
        // refresh the ped model so the depleted gun visibly leaves the player's hand.
        int best = 0;
        for (int slot = MAX_SLOTS - 1; slot >= 1; --slot) {
            if (IsSlotUsable(player->m_aWeapons[slot])) {
                best = slot;
                break;
            }
        }
        player->SetCurrentWeapon(best);
        player->MakeChangesForNewWeapon(best);
        player->m_nSelectedWepSlot = static_cast<unsigned char>(best);
    }
}

static void CollectSlots(CPlayerPed* player, std::vector<SlotInfo>& out)
{
    out.clear();

    for (int slot = 0; slot < MAX_SLOTS; ++slot) {
        CWeapon& weapon = player->m_aWeapons[slot];
        eWeaponType type = weapon.m_eWeaponType;
        const bool isUnarmedSlot = (slot == 0);

        // 过滤 16(投射弹头) 与 35(飞机机炮)
        if (type == WEAPONTYPE_ROCKET || type == WEAPONTYPE_HELICANNON)
            continue;

        // 只有真正可用的武器（近战 / 特殊道具 / 还有弹药）才算“持有”。
        // 弹药耗尽的枪械按空槽处理，避免它继续留在轮盘里并被强制装备。
        const bool usable = isUnarmedSlot || IsSlotUsable(weapon);

        if (!isUnarmedSlot && !usable && gSettings.skipEmptySlots)
            continue;

        SlotInfo info{};
        info.slot = slot;
        info.type = (usable && static_cast<unsigned int>(type) <= MAX_WEAPON_TYPE)
            ? type
            : WEAPONTYPE_UNARMED;
        info.ammo = usable ? weapon.m_nAmmoTotal : 0u;
        info.hasWeapon = usable;
        out.push_back(info);
    }

    if (out.empty()) {
        SlotInfo fist{};
        fist.slot = 0;
        fist.type = WEAPONTYPE_UNARMED;
        fist.hasWeapon = true;
        out.push_back(fist);
    }
}

static int SlotFromAngle(float angleDeg, int count)
{
    float a = angleDeg;
    while (a < 0.0f) a += 360.0f;
    while (a >= 360.0f) a -= 360.0f;
    int idx = static_cast<int>(a / (360.0f / count));
    if (idx >= count) idx = count - 1;
    if (idx < 0) idx = 0;
    return idx;
}

static void ApplySelectedWeapon()
{
    CPlayerPed* player = FindPlayerPed();
    if (!player)
        return;

    std::vector<SlotInfo> slots;
    CollectSlots(player, slots);
    if (gSelectedSlot < 0 || gSelectedSlot >= static_cast<int>(slots.size()))
        return;

    const SlotInfo& sel = slots[gSelectedSlot];
    if (!sel.hasWeapon)
        return;

    int targetSlot = sel.slot;
    if (targetSlot < 0 || targetSlot >= MAX_SLOTS)
        return;
    // Never force-equip a slot the player cannot actually use (e.g. a dry gun),
    // otherwise the empty weapon would end up stuck in the player's hands.
    if (targetSlot != 0 && !IsSlotUsable(player->m_aWeapons[targetSlot]))
        return;

    if (player->m_nCurrentWeapon != targetSlot) {
        player->SetCurrentWeapon(targetSlot);
        player->MakeChangesForNewWeapon(targetSlot);
        player->m_nSelectedWepSlot = static_cast<unsigned char>(targetSlot);

        // 修复：VC Plugin-SDK 中的成员名为 m_eWeaponState
        if (targetSlot == 2 && player->m_aWeapons[2].m_eWeaponType == WEAPONTYPE_DETONATOR_GRENADE) {
            player->m_aWeapons[2].m_eWeaponState = WEAPONSTATE_READY;
        }
    }
}

static void StealMouseForAim()
{
    if (!gWheelOpen)
        return;

    auto& mouse = CPad::NewMouseControllerState;
    float mx = mouse.x;
    float my = -mouse.y;
    if (gSettings.invertMouseVertical)
        my = -my;

    gAimX += mx;
    gAimY += my;

    float len = std::sqrt(gAimX * gAimX + gAimY * gAimY);
    const float maxLen = gSettings.wheelRadius * 1.15f;
    if (len > maxLen && len > 0.001f) {
        gAimX = (gAimX / len) * maxLen;
        gAimY = (gAimY / len) * maxLen;
    }

    mouse.x = 0.0f;
    mouse.y = 0.0f;
    CPad::PCTempMouseControllerState.x = 0.0f;
    CPad::PCTempMouseControllerState.y = 0.0f;
}

static void LockCameraMouse()
{
    if (!gMouseAccelLocked) {
        gSavedMouseAccelH = CCamera::m_fMouseAccelHorzntal;
        gSavedMouseAccelV = CCamera::m_fMouseAccelVertical;
        gMouseAccelLocked = true;
    }
    CCamera::m_fMouseAccelHorzntal = 0.0f;
    CCamera::m_fMouseAccelVertical = 0.0f;
}

static void UnlockCameraMouse()
{
    if (!gMouseAccelLocked)
        return;
    CCamera::m_fMouseAccelHorzntal = gSavedMouseAccelH;
    CCamera::m_fMouseAccelVertical = gSavedMouseAccelV;
    gMouseAccelLocked = false;
}

static void OpenWheel()
{
    if (gWheelOpen)
        return;
    CPlayerPed* player = FindPlayerPed();
    if (!player)
        return;

    gWheelOpen = true;
    gOpenSlot = player->m_nSelectedWepSlot;
    if (gOpenSlot >= MAX_SLOTS)
        gOpenSlot = player->m_nCurrentWeapon;
    gAimX = 0.0f;
    gAimY = 0.0f;

    if (!gIconsTried)
        LoadWeaponIcons();

    {
        std::vector<SlotInfo> slots;
        CollectSlots(player, slots);
        gSelectedSlot = 0;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].slot == gOpenSlot) {
                gSelectedSlot = static_cast<int>(i);
                break;
            }
        }
    }

    if (gSettings.enableSlowMotion && !gSlowMotionActive) {
        gSavedTimeScale = CTimer::ms_fTimeScale;
        CTimer::ms_fTimeScale = gSettings.slowMotionSpeed;
        gSlowMotionActive = true;
    }

    LockCameraMouse();

    RECT rc;
    HWND hwnd = GetActiveWindow();
    if (hwnd && GetClientRect(hwnd, &rc)) {
        POINT center{ (rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2 };
        ClientToScreen(hwnd, &center);
        SetCursorPos(center.x, center.y);
    }
}

static void CloseWheel(bool applySelection)
{
    if (!gWheelOpen)
        return;

    gWheelOpen = false;
    UnlockCameraMouse();

    if (gSlowMotionActive) {
        CTimer::ms_fTimeScale = gSavedTimeScale;
        gSlowMotionActive = false;
    }

    if (applySelection)
        ApplySelectedWeapon();
}

// ---------------------------------------------------------------------------
// Gamepad (GInput aware)
// ---------------------------------------------------------------------------
static int QueryGInputControlsSet()
{
    if (!gGInputPad)
        return 0;
    GINPUT_PAD_SETTINGS padSettings{};
    padSettings.cbSize = sizeof(GINPUT_PAD_SETTINGS);
    gGInputPad->SendConstEvent(GINPUT_EVENT_FETCH_PAD_SETTINGS, &padSettings);
    return static_cast<int>(padSettings.ControlsSet);
}

static void OnGInputSettingsReload()
{
    if (gSettings.gamepadControlsSet > 0)
        return;
    gGamepadDetectTries = 0;
    gGamepadControlsSet = QueryGInputControlsSet();
}

// GInput's export is only valid once GInputVC.asi finished its own init, and
// GInput_Load caches its result forever (a failed call hands out a dummy pad for
// the rest of the process). So it is deliberately NOT called from initRwEvent -
// the first in-game frame is the earliest safe point.
static void UpdateGamepadDetection()
{
    if (!gSettings.enableGamepad)
        return;

    if (!gGamepadInitDone) {
        gGamepadInitDone = true;
        IGInputPad* pad = nullptr;
        if (GInput_Load(&pad) && pad && pad->GetVersion() > 0) {
            gGInputPad = pad;
            pad->SendEvent(GINPUT_EVENT_REGISTER_SETTINGS_RELOAD_CALLBACK,
                reinterpret_cast<void*>(&OnGInputSettingsReload));
        }
    }

    if (gSettings.gamepadControlsSet > 0) {
        gGamepadControlsSet = gSettings.gamepadControlsSet;
        return;
    }

    // Auto-detect: retry for a while, the pad settings may not be pushed yet on
    // the very first frames.
    if (gGamepadControlsSet != 0 || !gGInputPad || gGamepadDetectTries > 240)
        return;
    ++gGamepadDetectTries;
    if ((gGamepadDetectTries & 0x1F) == 0)
        gGamepadControlsSet = QueryGInputControlsSet();
}

static void InitGamepad()
{
    gGInputPad = nullptr;
    gGamepadControlsSet = 0;
    gGamepadInitDone = false;
    gGamepadDetectTries = 0;
    // Nothing is loaded here on purpose - see UpdateGamepadDetection().
}

// Optional ini override (GamepadOpenButton), 0 = pick the button from the GInput
// control set.
enum ePadWheelButton {
    PADWHEEL_AUTO = 0,
    PADWHEEL_L2,
    PADWHEEL_L1,
    PADWHEEL_R1,
    PADWHEEL_R2,
    PADWHEEL_DPAD_LEFT,
    PADWHEEL_DPAD_RIGHT,
    PADWHEEL_DPAD_UP,
    PADWHEEL_DPAD_DOWN,
    PADWHEEL_SELECT,
    PADWHEEL_START,
    PADWHEEL_CIRCLE,
    PADWHEEL_CROSS,
};

static bool PadButtonHeld(const CControllerState& st, int button)
{
    switch (button) {
    case PADWHEEL_L2:          return st.LeftShoulder2 != 0;
    case PADWHEEL_L1:          return st.LeftShoulder1 != 0;
    case PADWHEEL_R1:          return st.RightShoulder1 != 0;
    case PADWHEEL_R2:          return st.RightShoulder2 != 0;
    case PADWHEEL_DPAD_LEFT:   return st.DPadLeft != 0;
    case PADWHEEL_DPAD_RIGHT:  return st.DPadRight != 0;
    case PADWHEEL_DPAD_UP:     return st.DPadUp != 0;
    case PADWHEEL_DPAD_DOWN:   return st.DPadDown != 0;
    case PADWHEEL_SELECT:      return st.Select != 0;
    case PADWHEEL_START:       return st.Start != 0;
    case PADWHEEL_CIRCLE:      return st.ButtonCircle != 0;
    case PADWHEEL_CROSS:       return st.ButtonCross != 0;
    default:                   return false;
    }
}

// Only trust the pad state while a pad is actually connected and in use. GInput
// mirrors some keyboard/mouse input into the pad structure, so without this guard
// a mouse-wheel click can look like a D-Pad press and pop the wheel open.
static bool IsPadInUse()
{
    if (!gGInputPad)
        return true; // no GInput: the game's own pad handler owns the state
    return gGInputPad->IsPadConnected() && gGInputPad->HasPadInHands();
}

// GInput control set 1 is PS2 Vice City style, set 5 is GTA IV style. In IV
// style D-Pad Left is the weapon action, so it doubles as the wheel button; L2
// there is "aim" and must never open the wheel - which is what the old
// "accept both" fallback did whenever detection failed.
static bool IsGamepadWheelButtonDown()
{
    if (!gSettings.enableGamepad)
        return false;
    if (!IsPadInUse())
        return false;
    // GInput can mirror mouse input onto pad buttons; a wheel notch must never
    // pop the wheel open.
    if (gPadOpenBlockFrames > 0)
        return false;

    const CControllerState& state = Pads[0].NewState;

    if (gSettings.gamepadOpenButton != PADWHEEL_AUTO)
        return PadButtonHeld(state, gSettings.gamepadOpenButton);

    switch (gGamepadControlsSet) {
    case 1:  return PadButtonHeld(state, PADWHEEL_L2);
    default: return PadButtonHeld(state, PADWHEEL_DPAD_LEFT);
    }
}

// Right analog stick -> absolute aim vector, in the same internal convention the
// mouse pipeline uses (gAimY is negative when aiming up).
static void ReadGamepadStick()
{
    gPadAimActive = false;
    if (!gSettings.enableGamepad || !gWheelOpen)
        return;

    const CControllerState& state = Pads[0].NewState;
    float nx = static_cast<float>(state.RightStickX) / 128.0f;
    float ny = static_cast<float>(state.RightStickY) / 128.0f;
    if (gSettings.gamepadInvertVertical)
        ny = -ny;

    const float magnitude = std::sqrt(nx * nx + ny * ny);
    const float deadzone = gSettings.gamepadDeadzone;
    if (magnitude < deadzone || magnitude < 0.0001f)
        return;

    const float clamped = (magnitude > 1.0f) ? 1.0f : magnitude;
    const float t = (clamped - deadzone) / (1.0f - deadzone);
    const float length = gSettings.wheelRadius * 1.15f * ((t < 0.0f) ? 0.0f : t);

    gPadAimX = (nx / magnitude) * length;
    gPadAimY = -(ny / magnitude) * length; // stick up (+) -> aim up (-)
    gPadAimActive = true;
}

// Rotate the aim vector by whole sectors so D-Pad Up/Down can step slot by slot.
static void RotateAimBySector(int steps, int count)
{
    if (count <= 0)
        return;

    const float sector = 360.0f / static_cast<float>(count);
    float length = std::sqrt(gAimX * gAimX + gAimY * gAimY);
    float angleDeg;

    if (length < gSettings.selectDeadzone) {
        length = gSettings.wheelRadius * 0.8f;
        angleDeg = sector * static_cast<float>(gSelectedSlot);
    }
    else {
        angleDeg = std::atan2(gAimX, -gAimY) * (180.0f / 3.14159265f);
    }

    angleDeg += sector * static_cast<float>(steps);
    const float rad = angleDeg * (3.14159265f / 180.0f);
    gAimX = length * std::sin(rad);
    gAimY = -length * std::cos(rad);
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
static bool IsPrimaryKeyDown()
{
    if (gSettings.primaryKey > 0 && (GetAsyncKeyState(gSettings.primaryKey) & 0x8000))
        return true;
    if (gSettings.secondaryKey > 0 && (GetAsyncKeyState(gSettings.secondaryKey) & 0x8000))
        return true;
    return IsGamepadWheelButtonDown();
}

static void UpdateSelection()
{
    CPlayerPed* player = FindPlayerPed();
    if (!player)
        return;

    std::vector<SlotInfo> slots;
    CollectSlots(player, slots);
    const int count = static_cast<int>(slots.size());
    if (count <= 0)
        return;

    // Right stick takes over the aim vector whenever it is deflected.
    ReadGamepadStick();
    if (gPadAimActive) {
        gAimX = gPadAimX;
        gAimY = gPadAimY;
    }

    // D-Pad Up/Down steps one sector at a time (fallback + fine control).
    if (gSettings.enableGamepad && gSettings.gamepadDPadStep) {
        const CControllerState& state = Pads[0].NewState;
        const bool up = (state.DPadUp != 0);
        const bool down = (state.DPadDown != 0);
        if (up && !gPadStepUp) {
            RotateAimBySector(-1, count);
        }
        else if (down && !gPadStepDown) {
            RotateAimBySector(1, count);
        }
        gPadStepUp = up;
        gPadStepDown = down;
    }
    else {
        gPadStepUp = false;
        gPadStepDown = false;
    }

    float len = std::sqrt(gAimX * gAimX + gAimY * gAimY);
    if (len < gSettings.selectDeadzone) {
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].slot == gOpenSlot) {
                gSelectedSlot = static_cast<int>(i);
                return;
            }
        }
        gSelectedSlot = 0;
        return;
    }

    float angleDeg = std::atan2(gAimX, -gAimY) * (180.0f / 3.14159265f);
    gSelectedSlot = SlotFromAngle(angleDeg, count);
}

// ---------------------------------------------------------------------------
// Camera lock
// ---------------------------------------------------------------------------
static int __fastcall LookAroundLeftRightHook(CPad* _this, void* /*edx*/)
{
    if (gWheelOpen)
        return 0;
    return _this->LookAroundLeftRight();
}

static int __fastcall LookAroundUpDownHook(CPad* _this, void* /*edx*/)
{
    if (gWheelOpen)
        return 0;
    return _this->LookAroundUpDown();
}

static void __cdecl UpdateMouseHook()
{
    plugin::CallDynGlobal(ADDRESS_BY_VERSION(0x4AD820, 0x4AD840, 0x4AD6F0));
    if (gWheelOpen) {
        StealMouseForAim();
        LockCameraMouse();
    }
}

// Kill vanilla weapon cycling at its source instead of guessing at keys: every
// switch request (keyboard bind, mouse wheel, D-Pad left/right, in-game or in a
// cutscene) funnels through these two CPad queries, and CPlayerPed's switch
// handler has no other weapon-cycling input.
static void DisableVanillaWeaponSwitch()
{
    static const unsigned char kReturnFalse[] = { 0x31, 0xC0, 0xC3 }; // xor eax,eax; ret

    patch::SetRaw(ADDRESS_BY_VERSION(0x4AA560, 0x4AA580, 0x4AA430),
        const_cast<unsigned char*>(kReturnFalse), sizeof(kReturnFalse)); // CycleWeaponLeftJustDown
    patch::SetRaw(ADDRESS_BY_VERSION(0x4AA530, 0x4AA550, 0x4AA400),
        const_cast<unsigned char*>(kReturnFalse), sizeof(kReturnFalse)); // CycleWeaponRightJustDown
}

static void InstallHooks()
{
    patch::RedirectCall(ADDRESS_BY_VERSION(0x4AB6CA, 0x4AB6EA, 0x4AB59A), UpdateMouseHook);

    static const uintptr_t kLookLR_10[] = { 0x4711F2, 0x47C062, 0x481F35, 0x482935 };
    static const uintptr_t kLookUD_10[] = { 0x471206, 0x47C082, 0x481F55, 0x482955 };
    static const uintptr_t kLookLR_11[] = { 0x4711F2, 0x47C062, 0x481F35, 0x482935 };
    static const uintptr_t kLookUD_11[] = { 0x471206, 0x47C082, 0x481F55, 0x482955 };
    static const uintptr_t kLookLR_ST[] = { 0x4700E7, 0x47BE8F, 0x481AB3, 0x48267A };
    static const uintptr_t kLookUD_ST[] = { 0x4700F1, 0x47BE99, 0x481ABD, 0x482684 };

    const uintptr_t* lr = kLookLR_10;
    const uintptr_t* ud = kLookUD_10;
    if (GetGameVersion() == GAME_11EN) {
        lr = kLookLR_11;
        ud = kLookUD_11;
    }
    else if (GetGameVersion() == GAME_STEAM) {
        lr = kLookLR_ST;
        ud = kLookUD_ST;
    }

    for (int i = 0; i < 4; ++i) {
        patch::RedirectCall(lr[i], LookAroundLeftRightHook);
        patch::RedirectCall(ud[i], LookAroundUpDownHook);
    }

    if (gSettings.disableVanillaWeaponSwitch)
        DisableVanillaWeaponSwitch();
}

static void SuppressCombatInput()
{
    if (!gWheelOpen)
        return;

    auto& st = Pads[0].NewState;
    st.ButtonCircle = 0;
    st.ButtonCross = 0;
    st.ButtonSquare = 0;
    st.ButtonTriangle = 0;
    st.LeftShoulder1 = 0;
    st.LeftShoulder2 = 0;
    st.RightShoulder1 = 0;
    st.RightShoulder2 = 0;
    st.DPadUp = 0;
    st.DPadDown = 0;
    st.DPadLeft = 0;
    st.DPadRight = 0;
    // Freeze the right stick so the camera does not drift while selecting.
    st.RightStickX = 0;
    st.RightStickY = 0;

    CPad::NewMouseControllerState.lmb = 0;
    CPad::NewMouseControllerState.rmb = 0;
    CPad::NewMouseControllerState.x = 0;
    CPad::NewMouseControllerState.y = 0;
}

// ---------------------------------------------------------------------------
// Texture loading & cleanup
// ---------------------------------------------------------------------------
static RwTexture* CreateTextureFromPng(const char* path)
{
    int w = 0, h = 0, comp = 0;
    unsigned char* data = stbi_load(path, &w, &h, &comp, 4);
    if (!data || w <= 0 || h <= 0) {
        if (data)
            stbi_image_free(data);
        return nullptr;
    }

    RwRaster* raster = RwRasterCreate(w, h, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
    if (!raster) {
        stbi_image_free(data);
        return nullptr;
    }

    RwUInt8* pixels = RwRasterLock(raster, 0, rwRASTERLOCKWRITE | rwRASTERLOCKNOFETCH);
    if (!pixels) {
        RwRasterDestroy(raster);
        stbi_image_free(data);
        return nullptr;
    }

    const int stride = RwRasterGetStride(raster);
    for (int y = 0; y < h; ++y) {
        unsigned char* dst = pixels + y * stride;
        const unsigned char* src = data + y * w * 4;
        for (int x = 0; x < w; ++x) {
            dst[x * 4 + 0] = src[x * 4 + 2]; // B
            dst[x * 4 + 1] = src[x * 4 + 1]; // G
            dst[x * 4 + 2] = src[x * 4 + 0]; // R
            dst[x * 4 + 3] = src[x * 4 + 3]; // A
        }
    }
    RwRasterUnlock(raster);
    stbi_image_free(data);

    RwTexture* tex = RwTextureCreate(raster);
    if (tex) {
        // The PNGs are 256x256 and get drawn at roughly a third of that, so a
        // linear filter is what keeps the icons from aliasing.
        RwTextureSetFilterMode(tex, gSettings.iconFilter ? rwFILTERLINEAR : rwFILTERNEAREST);
        RwTextureSetAddressing(tex, rwTEXTUREADDRESSCLAMP);
    }
    return tex;
}

static void LoadWeaponIcons()
{
    if (gIconsReady || gIconsTried)
        return;
    gIconsTried = true;

    char asiDir[MAX_PATH] = {};
    HMODULE hModule = NULL;
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(&LoadWeaponIcons),
        &hModule
    );
    GetModuleFileNameA(hModule, asiDir, MAX_PATH);
    char* slash = strrchr(asiDir, '\\');
    if (slash)
        *slash = '\0';

    int found = 0;
    for (int i = 0; i <= MAX_WEAPON_TYPE; ++i) {
        char path[MAX_PATH] = {}; // 加上显式初始化以消除警告
        sprintf_s(path, "%s\\weapvww\\w%02d.png", asiDir, i);

        RwTexture* tex = CreateTextureFromPng(path);
        if (tex) {
            gWeaponIcons[i].m_pTexture = tex;
            ++found;
        }
    }

    gIconsReady = found > 0;
}

static void FreeWeaponIcons()
{
    for (int i = 0; i <= MAX_WEAPON_TYPE; ++i) {
        if (gWeaponIcons[i].m_pTexture) {
            RwTextureDestroy(gWeaponIcons[i].m_pTexture);
            gWeaponIcons[i].m_pTexture = nullptr;
        }
    }
    gIconsReady = false;
    gIconsTried = false;
}

static CSprite2d* GetWeaponSprite(eWeaponType type)
{
    if (static_cast<unsigned int>(type) > MAX_WEAPON_TYPE)
        return nullptr;

    if (!gIconsTried && gWheelOpen)
        LoadWeaponIcons();

    if (gWeaponIcons[type].m_pTexture)
        return &gWeaponIcons[type];
    return nullptr;
}

// ---------------------------------------------------------------------------
// RenderWare Native 2D Primitive Drawing
// ---------------------------------------------------------------------------
static inline void Set2DVertex(RwIm2DVertex& v, float x, float y, CRGBA col)
{
    RwIm2DVertexSetScreenX(&v, x);
    RwIm2DVertexSetScreenY(&v, y);
    RwIm2DVertexSetScreenZ(&v, 0.0f);
    RwIm2DVertexSetRecipCameraZ(&v, 1.0f);
    RwIm2DVertexSetIntRGBA(&v, col.r, col.g, col.b, col.a);
}

static void DrawRwSpoke(float cx, float cy, float r0, float r1,
    float angleDeg, float halfThick, CRGBA color);

static CRGBA ScaleAlpha(CRGBA color, float factor)
{
    if (factor < 0.0f) factor = 0.0f;
    if (factor > 1.0f) factor = 1.0f;
    return CRGBA(color.r, color.g, color.b,
        static_cast<unsigned char>(color.a * factor + 0.5f));
}

static void SetRw2DState()
{
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void*)nullptr);
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)TRUE);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDINVSRCALPHA);
}

// A single band of a ring, drawn as an explicit triangle list. A triangle list
// (instead of the old tristrip) is what makes it possible to vary the colour
// radially *and* along the arc at the same time - that is what produces the
// soft edges and the smooth fade at the ends of the highlighted sector.
static void DrawRwRingBand(float cx, float cy, float r0, float r1,
    float a0Deg, float a1Deg, int steps,
    CRGBA innerColor, CRGBA outerColor, float angularFeatherDeg)
{
    if (steps < 1)
        steps = 1;

    std::vector<RwIm2DVertex> verts;
    verts.reserve(static_cast<size_t>(steps) * 6);

    const float span = a1Deg - a0Deg;
    const float stepDeg = span / static_cast<float>(steps);
    const float feather = (angularFeatherDeg < 0.0f) ? 0.0f : angularFeatherDeg;

    auto taper = [&](float travelled) -> float {
        if (feather <= 0.0f)
            return 1.0f;
        const float edge = (std::fmin)(travelled, span - travelled);
        if (edge >= feather)
            return 1.0f;
        const float k = edge / feather;
        return k * k * (3.0f - 2.0f * k); // smoothstep keeps the falloff banding-free
    };

    for (int i = 0; i < steps; ++i) {
        const float t0 = taper(stepDeg * static_cast<float>(i));
        const float t1 = taper(stepDeg * static_cast<float>(i + 1));

        const float d0 = (a0Deg + stepDeg * static_cast<float>(i)) * (3.14159265f / 180.0f);
        const float d1 = (a0Deg + stepDeg * static_cast<float>(i + 1)) * (3.14159265f / 180.0f);
        const float c0 = std::cos(d0), s0 = std::sin(d0);
        const float c1 = std::cos(d1), s1 = std::sin(d1);

        const CRGBA in0 = ScaleAlpha(innerColor, t0);
        const CRGBA out0 = ScaleAlpha(outerColor, t0);
        const CRGBA in1 = ScaleAlpha(innerColor, t1);
        const CRGBA out1 = ScaleAlpha(outerColor, t1);

        RwIm2DVertex v;
        Set2DVertex(v, cx + r0 * c0, cy + r0 * s0, in0);  verts.push_back(v);
        Set2DVertex(v, cx + r0 * c1, cy + r0 * s1, in1);  verts.push_back(v);
        Set2DVertex(v, cx + r1 * c0, cy + r1 * s0, out0); verts.push_back(v);

        Set2DVertex(v, cx + r0 * c1, cy + r0 * s1, in1);  verts.push_back(v);
        Set2DVertex(v, cx + r1 * c1, cy + r1 * s1, out1); verts.push_back(v);
        Set2DVertex(v, cx + r1 * c0, cy + r1 * s0, out0); verts.push_back(v);
    }

    SetRw2DState();
    RwIm2DRenderPrimitive(rwPRIMTYPETRILIST, verts.data(), static_cast<RwInt32>(verts.size()));
}

// Anti-aliased ring: the silhouette fades to transparent over `feather` pixels on
// both edges, which removes the stair-stepping the hard tristrip produced.
static void DrawRwRingSoft(float cx, float cy, float r0, float r1,
    float a0Deg, float a1Deg, int steps, CRGBA color,
    float feather, float angularFeatherDeg)
{
    if (r1 <= r0)
        return;

    if (feather <= 0.0001f) {
        DrawRwRingBand(cx, cy, r0, r1, a0Deg, a1Deg, steps, color, color, angularFeatherDeg);
        return;
    }

    const float f = (std::fmin)(feather, (r1 - r0) * 0.5f);
    const CRGBA clear = ScaleAlpha(color, 0.0f);

    DrawRwRingBand(cx, cy, r0 - f, r0, a0Deg, a1Deg, steps, clear, color, angularFeatherDeg);
    DrawRwRingBand(cx, cy, r0, r1 - f, a0Deg, a1Deg, steps, color, color, angularFeatherDeg);
    DrawRwRingBand(cx, cy, r1 - f, r1, a0Deg, a1Deg, steps, color, clear, angularFeatherDeg);
}

// Same as DrawRwRingSoft, but the body itself is a radial gradient: this is what
// gives the base plate its depth instead of one flat fill colour.
static void DrawRwRingSoftGrad(float cx, float cy, float r0, float r1,
    float a0Deg, float a1Deg, int steps,
    CRGBA innerColor, CRGBA outerColor, float feather, float angularFeatherDeg)
{
    if (r1 <= r0)
        return;

    const float f = (feather <= 0.0001f) ? 0.0f : (std::fmin)(feather, (r1 - r0) * 0.5f);

    DrawRwRingBand(cx, cy, r0 - f, r0, a0Deg, a1Deg, steps,
        ScaleAlpha(innerColor, 0.0f), innerColor, angularFeatherDeg);
    DrawRwRingBand(cx, cy, r0, r1 - f, a0Deg, a1Deg, steps,
        innerColor, outerColor, angularFeatherDeg);
    DrawRwRingBand(cx, cy, r1 - f, r1, a0Deg, a1Deg, steps,
        outerColor, ScaleAlpha(outerColor, 0.0f), angularFeatherDeg);
}

static void DrawRwSpokeSoft(float cx, float cy, float r0, float r1,
    float angleDeg, float halfThick, CRGBA color)
{
    DrawRwSpoke(cx, cy, r0, r1, angleDeg, halfThick * 2.2f, ScaleAlpha(color, 0.30f));
    DrawRwSpoke(cx, cy, r0, r1, angleDeg, halfThick * 1.35f, ScaleAlpha(color, 0.55f));
    DrawRwSpoke(cx, cy, r0, r1, angleDeg, halfThick, color);
}

// Soft-edged disc built from the same primitives.
static void DrawRwDiscSoft(float cx, float cy, float radius, int steps,
    CRGBA innerColor, CRGBA outerColor, float feather)
{
    if (radius <= 0.0f)
        return;

    const float f = (std::fmin)(feather, radius * 0.5f);
    const float body = radius - f;

    if (body > 0.0f)
        DrawRwRingBand(cx, cy, 0.0f, body, 0.0f, 360.0f, steps, innerColor, outerColor, 0.0f);
    if (f > 0.0001f)
        DrawRwRingBand(cx, cy, body, radius, 0.0f, 360.0f, steps, outerColor,
            ScaleAlpha(outerColor, 0.0f), 0.0f);
}

// Vertical gradient fill (used for the dimmed backdrop).
static void DrawRwRectGradient(float x0, float y0, float x1, float y1,
    CRGBA top, CRGBA bottom)
{
    RwIm2DVertex verts[6];
    Set2DVertex(verts[0], x0, y0, top);
    Set2DVertex(verts[1], x1, y0, top);
    Set2DVertex(verts[2], x0, y1, bottom);
    Set2DVertex(verts[3], x1, y0, top);
    Set2DVertex(verts[4], x1, y1, bottom);
    Set2DVertex(verts[5], x0, y1, bottom);

    SetRw2DState();
    RwIm2DRenderPrimitive(rwPRIMTYPETRILIST, verts, 6);
}

static void DrawRwCircleFan(float cx, float cy, float radius, int steps, CRGBA color)
{
    if (steps < 3 || steps > 120) return;
    std::vector<RwIm2DVertex> verts(steps + 2);

    Set2DVertex(verts[0], cx, cy, color);
    float stepRad = (2.0f * 3.14159265f) / float(steps);

    for (int i = 0; i <= steps; ++i) {
        float a = float(i) * stepRad;
        Set2DVertex(verts[i + 1], cx + radius * std::cos(a), cy + radius * std::sin(a), color);
    }

    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void*)nullptr);
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)TRUE);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDINVSRCALPHA);

    RwIm2DRenderPrimitive(rwPRIMTYPETRIFAN, verts.data(), static_cast<RwInt32>(verts.size()));
}

static void DrawRwRingSector(float cx, float cy, float r0, float r1,
    float a0Deg, float a1Deg, int steps, CRGBA color)
{
    if (steps < 2) steps = 2;
    int vertCount = (steps + 1) * 2;
    std::vector<RwIm2DVertex> verts(vertCount);

    float stepDeg = (a1Deg - a0Deg) / float(steps);

    for (int i = 0; i <= steps; ++i) {
        float deg = a0Deg + float(i) * stepDeg;
        float rad = deg * (3.14159265f / 180.0f);
        float c = std::cos(rad);
        float s = std::sin(rad);

        Set2DVertex(verts[i * 2 + 0], cx + r1 * c, cy + r1 * s, color);
        Set2DVertex(verts[i * 2 + 1], cx + r0 * c, cy + r0 * s, color);
    }

    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void*)nullptr);
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)TRUE);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDINVSRCALPHA);

    RwIm2DRenderPrimitive(rwPRIMTYPETRISTRIP, verts.data(), vertCount);
}

static void DrawRwCircleOutline(float cx, float cy, float radius, float halfThick, int steps, CRGBA color)
{
    DrawRwRingSector(cx, cy, radius - halfThick, radius + halfThick, 0.0f, 360.0f, steps, color);
}

static void DrawRwSpoke(float cx, float cy, float r0, float r1,
    float angleDeg, float halfThick, CRGBA color)
{
    const float a = angleDeg * (3.14159265f / 180.0f);
    const float dx = std::cos(a);
    const float dy = std::sin(a);
    const float nx = -dy * halfThick;
    const float ny = dx * halfThick;

    RwIm2DVertex verts[4];
    Set2DVertex(verts[0], cx + r0 * dx - nx, cy + r0 * dy - ny, color);
    Set2DVertex(verts[1], cx + r1 * dx - nx, cy + r1 * dy - ny, color);
    Set2DVertex(verts[2], cx + r0 * dx + nx, cy + r0 * dy + ny, color);
    Set2DVertex(verts[3], cx + r1 * dx + nx, cy + r1 * dy + ny, color);

    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void*)nullptr);
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)FALSE);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)TRUE);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDINVSRCALPHA);

    RwIm2DRenderPrimitive(rwPRIMTYPETRISTRIP, verts, 4);
}

static void BeginText()
{
    CFont::SetBackgroundOff();
    CFont::SetBackGroundOnlyTextOff();
    CFont::SetWrapx(SCREEN_WIDTH);
    CFont::SetCentreSize(SCREEN_WIDTH);
    CFont::SetAlphaFade(255.0f);
    CFont::SetPropOn();
    CFont::SetDropShadowPosition(0);
    CFont::SetSlant(0.0f);
}

static void DrawWeaponIcon(eWeaponType type, float x, float y, float size, CRGBA color)
{
    CSprite2d* sprite = GetWeaponSprite(type);
    if (!sprite)
        return;
    CRect rect(x - size * 0.5f, y - size * 0.5f, x + size * 0.5f, y + size * 0.5f);
    sprite->SetRenderState();
    sprite->Draw(rect, color);
}

static void DrawWheel()
{
    if (!gWheelOpen)
        return;

    CPlayerPed* player = FindPlayerPed();
    if (!player)
        return;

    if (!gIconsTried)
        LoadWeaponIcons();

    std::vector<SlotInfo> slots;
    CollectSlots(player, slots);
    const int count = static_cast<int>(slots.size());
    if (count == 0)
        return;
    if (gSelectedSlot >= count)
        gSelectedSlot = count - 1;

    const float cx = SCREEN_COORD_CENTER_X;
    const float cy = SCREEN_COORD_CENTER_Y;
    const float r0 = SCREEN_MULTIPLIER(gSettings.wheelInnerRadius);
    const float r1 = SCREEN_MULTIPLIER(gSettings.wheelRadius);

    // 抗锯齿羽化宽度（1080p 单位），所有圆环/扇区边缘共用
    const float px = SCREEN_MULTIPLIER(gSettings.ringFeather);

    // 1. 背景：上下渐变的暗场（替代原来的三层平涂矩形，不再有接缝和硬边）
    if (gSettings.enableBackgroundBlur) {
        DrawRwRectGradient(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT * 0.5f,
            CRGBA(5, 2, 14, 30), CRGBA(7, 3, 18, 80));
        DrawRwRectGradient(0.0f, SCREEN_HEIGHT * 0.5f, SCREEN_WIDTH, SCREEN_HEIGHT,
            CRGBA(7, 3, 18, 80), CRGBA(3, 1, 9, 30));
    }
    else {
        CSprite2d::DrawRect(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT), CRGBA(8, 4, 18, 55));
    }
    CSprite2d::SetRecipNearClip();

    const float sector = 360.0f / count;
    const float spokeHalf = SCREEN_MULTIPLIER(1.1f);

    // 2. 底盘：径向渐变 + 内外边缘羽化
    DrawRwRingSoftGrad(cx, cy, r0, r1, 0.0f, 360.0f, 96,
        CRGBA(17, 12, 29, 150), CRGBA(31, 22, 47, 180), px, 0.0f);

    // 2b. 外缘投影：向外柔和变暗，让轮盘在明亮的游戏画面上也有清晰的轮廓
    DrawRwRingSoftGrad(cx, cy, r1, r1 + SCREEN_MULTIPLIER(10.0f), 0.0f, 360.0f, 96,
        CRGBA(5, 3, 10, 110), ScaleAlpha(CRGBA(5, 3, 10, 110), 0.0f), px, 0.0f);

    // 3. 选中扇区：柔光填充 + 外缘渐隐高光（不再是纯白硬描边）
    {
        const float a0 = -90.0f + sector * gSelectedSlot;
        const float a1 = a0 + sector;

        DrawRwRingSoftGrad(cx, cy, r0, r1, a0, a1, 24,
            CRGBA(255, 190, 240, 58), CRGBA(255, 220, 250, 96), px, 2.5f);

        // 靠近外缘的一圈柔光
        DrawRwRingSoftGrad(cx, cy, r1 - SCREEN_MULTIPLIER(18.0f), r1, a0, a1, 24,
            ScaleAlpha(CRGBA(255, 215, 245, 0), 0.0f), CRGBA(255, 232, 252, 140), px, 3.0f);
    }

    // 4. 中心圆：柔和边缘的深色遮罩
    DrawRwDiscSoft(cx, cy, r0, 96, CRGBA(13, 9, 21, 195), CRGBA(7, 5, 12, 205), px);

    // 5. 放射状分割线（淡粉紫：RGB 255, 175, 235），带柔化光晕
    for (int i = 0; i < count; ++i) {
        const float ang = -90.0f + sector * i;
        DrawRwSpokeSoft(cx, cy, r0, r1, ang, spokeHalf, CRGBA(255, 175, 235, 60));
    }

    // 6. 内外双圈光环（图标框淡粉紫：RGB 255, 175, 235），羽化后不再起毛刺
    DrawRwRingSoft(cx, cy, r0 - SCREEN_MULTIPLIER(1.5f), r0 + SCREEN_MULTIPLIER(1.5f),
        0.0f, 360.0f, 96, CRGBA(255, 175, 235, 150), px, 0.0f);
    DrawRwRingSoft(cx, cy, r1 - SCREEN_MULTIPLIER(1.5f), r1 + SCREEN_MULTIPLIER(1.5f),
        0.0f, 360.0f, 96, CRGBA(255, 175, 235, 170), px, 0.0f);

    // 7. 绘制武器图标（应用 IconScale 缩放）
    for (int i = 0; i < count; ++i) {
        float a0 = -90.0f + sector * i;
        float a1 = a0 + sector;
        const bool selected = (i == gSelectedSlot);
        const SlotInfo& info = slots[i];

        const float midDeg = (a0 + a1) * 0.5f;
        const float midRad = midDeg * (3.14159265f / 180.0f);
        const float midR = (r0 + r1) * 0.5f;
        const float ix = cx + midR * std::cos(midRad);
        const float iy = cy + midR * std::sin(midRad);

        CSprite2d* sprite = GetWeaponSprite(info.type);
        if (!sprite || !info.hasWeapon)
            continue;

        float baseSize = 101.0f * gSettings.iconScale;
        float iconSize = SCREEN_MULTIPLIER(selected ? (baseSize * 1.238f) : baseSize);
        DrawWeaponIcon(info.type, ix, iy, iconSize, CRGBA(255, 255, 255, 255));
    }

    // 8. 中心文字
    if (!slots.empty()) {
        const SlotInfo& sel = slots[gSelectedSlot];
        const wchar_t* name = GetWeaponDisplayName(sel.type);
        bool hasAmmo = gSettings.showAmmo && sel.hasWeapon && sel.type != WEAPONTYPE_UNARMED && sel.ammo > 0;

        BeginText();
        // 武器名字：纯白
        if (gSettings.showWeaponName && name && name[0] != L'\0') {
            CFont::SetFontStyle(FONT_STANDARD);
            CFont::SetCentreOn();
            CFont::SetScale(SCREEN_MULTIPLIER(0.72f), SCREEN_MULTIPLIER(1.35f));
            CFont::SetColor(CRGBA(255, 255, 255, 255));
            CFont::SetDropColor(CRGBA(10, 10, 15, 230));
            CFont::SetDropShadowPosition(2);

            float nameY = hasAmmo ? (cy - SCREEN_MULTIPLIER(20.0f)) : (cy - SCREEN_MULTIPLIER(8.0f));
            CFont::PrintString(cx, nameY, const_cast<wchar_t*>(name));
        }

        // 弹药数字：霓虹粉色（Neon Pink）
        if (hasAmmo) {
            wchar_t ammoBuf[16];
            swprintf(ammoBuf, 16, L"%u", sel.ammo);
            CFont::SetFontStyle(FONT_STANDARD);
            CFont::SetSlant(0.0f);
            CFont::SetCentreOn();
            CFont::SetScale(SCREEN_MULTIPLIER(0.60f), SCREEN_MULTIPLIER(1.15f));
            CFont::SetColor(CRGBA(255, 105, 180, 255));
            CFont::SetDropColor(CRGBA(20, 5, 15, 220));
            CFont::SetDropShadowPosition(2);
            CFont::PrintString(cx, cy + SCREEN_MULTIPLIER(14.0f), ammoBuf);
        }
    }
}

// ---------------------------------------------------------------------------
// Process
// ---------------------------------------------------------------------------
static void ProcessWheel()
{
    UpdateGamepadDetection();

    // A raw mouse-wheel notch belongs to nothing in this mod, so it is sampled
    // here and then swallowed. The short lock also keeps the pad opener from
    // firing if GInput mirrors the notch onto a pad button.
    const bool wheelNotch = CPad::NewMouseControllerState.wheelUp != 0
        || CPad::NewMouseControllerState.wheelDown != 0
        || CPad::PCTempMouseControllerState.wheelUp != 0
        || CPad::PCTempMouseControllerState.wheelDown != 0;
    if (wheelNotch)
        gPadOpenBlockFrames = 10;
    else if (gPadOpenBlockFrames > 0)
        --gPadOpenBlockFrames;

    // Vanilla cycling is patched out at its source; the raw wheel counters are
    // cleared too so nothing else can consume them. Front end lists still need
    // their wheel scrolling, so this only runs during gameplay.
    if (gSettings.disableVanillaWeaponSwitch && !FrontEndMenuManager.m_bMenuActive) {
        CPad::NewMouseControllerState.wheelUp = 0;
        CPad::NewMouseControllerState.wheelDown = 0;
        CPad::PCTempMouseControllerState.wheelUp = 0;
        CPad::PCTempMouseControllerState.wheelDown = 0;
    }

    if (gSettings.disableVanillaCycle && gWheelOpen) {
        CPad::NewMouseControllerState.wheelUp = 0;
        CPad::NewMouseControllerState.wheelDown = 0;
    }

    if (!IsGameplayAllowed()) {
        if (gWheelOpen)
            CloseWheel(false);
        gWheelHeld = false;
        gPadStepUp = false;
        gPadStepDown = false;
        gPadAimActive = false;
        return;
    }

    // Keep the inventory honest: a weapon the player has emptied must leave the
    // player, otherwise it stays equipped with 0 ammo forever.
    if (gSettings.removeDepletedWeapons && !gWheelOpen)
        RemoveDepletedWeapons();

    bool held = IsPrimaryKeyDown();

    if (held && !gWheelHeld) {
        if (IsPlayerValidForWheel())
            OpenWheel();
        else
            gWheelHeld = true;
    }
    else if (held && gWheelOpen) {
        UpdateSelection();
    }
    else if (!held && gWheelHeld) {
        CloseWheel(gWheelOpen);
    }

    if (gWheelOpen) {
        if (!IsPlayerValidForWheel())
            CloseWheel(false);
        else
            SuppressCombatInput();
    }

    gWheelHeld = held;
}

// ---------------------------------------------------------------------------
// Entry
// ---------------------------------------------------------------------------
struct LSDCXX_WeaponWheelVC {
    LSDCXX_WeaponWheelVC() {
        Events::initRwEvent.after += [] {
            CIniReader ini("LSDCXX_WeaponWheelVC.ini");
            gSettings.primaryKey = ini.ReadInteger("configs", "PrimaryKey", 'Q');
            gSettings.secondaryKey = ini.ReadInteger("configs", "SecondaryKey", 0);
            gSettings.enableSlowMotion = ini.ReadInteger("configs", "EnableSlowMotion", 1);
            gSettings.slowMotionSpeed = ini.ReadFloat("configs", "SlowMotionSpeed", 0.15f);
            gSettings.invertMouseVertical = ini.ReadInteger("configs", "InvertMouseVertical", 0);
            gSettings.skipEmptySlots = ini.ReadInteger("configs", "SkipEmptySlots", 1);
            gSettings.allowInVehicle = ini.ReadInteger("configs", "AllowInVehicle", 0);
            gSettings.showAmmo = ini.ReadInteger("configs", "ShowAmmo", 1);
            gSettings.showWeaponName = ini.ReadInteger("configs", "ShowWeaponName", 1);
            gSettings.disableVanillaCycle = ini.ReadInteger("configs", "DisableVanillaCycle", 1);
            gSettings.disableVanillaWeaponSwitch = ini.ReadInteger("configs", "DisableVanillaWeaponSwitch", 1);
            gSettings.enableBackgroundBlur = ini.ReadInteger("configs", "EnableBackgroundBlur", 1);
            gSettings.removeDepletedWeapons = ini.ReadInteger("configs", "RemoveDepletedWeapons", 1);
            gSettings.enableGamepad = ini.ReadInteger("configs", "EnableGamepad", 1);
            gSettings.gamepadControlsSet = ini.ReadInteger("configs", "GamepadControlsSet", 0);
            gSettings.gamepadOpenButton = ini.ReadInteger("configs", "GamepadOpenButton", 0);
            gSettings.gamepadInvertVertical = ini.ReadInteger("configs", "GamepadInvertVertical", 0);
            gSettings.gamepadDPadStep = ini.ReadInteger("configs", "GamepadDPadStep", 1);
            gSettings.gamepadDeadzone = ini.ReadFloat("configs", "GamepadDeadzone", 0.25f);
            gSettings.wheelRadius = ini.ReadFloat("configs", "WheelRadius", 280.0f);
            gSettings.wheelInnerRadius = ini.ReadFloat("configs", "WheelInnerRadius", 110.0f);
            gSettings.selectDeadzone = ini.ReadFloat("configs", "SelectDeadzone", 30.0f);
            gSettings.iconScale = ini.ReadFloat("configs", "IconScale", 1.0f);
            gSettings.iconFilter = ini.ReadInteger("configs", "IconFilter", 1);
            gSettings.ringFeather = ini.ReadFloat("configs", "RingFeather", 1.6f);

            if (gSettings.slowMotionSpeed < 0.01f) gSettings.slowMotionSpeed = 0.01f;
            if (gSettings.slowMotionSpeed > 1.0f) gSettings.slowMotionSpeed = 1.0f;
            if (gSettings.wheelInnerRadius < 40.0f) gSettings.wheelInnerRadius = 40.0f;
            if (gSettings.wheelRadius <= gSettings.wheelInnerRadius)
                gSettings.wheelRadius = gSettings.wheelInnerRadius + 80.0f;
            if (gSettings.iconScale < 0.3f) gSettings.iconScale = 0.3f;
            if (gSettings.iconScale > 3.0f) gSettings.iconScale = 3.0f;
            if (gSettings.gamepadDeadzone < 0.0f) gSettings.gamepadDeadzone = 0.0f;
            if (gSettings.gamepadDeadzone > 0.9f) gSettings.gamepadDeadzone = 0.9f;
            if (gSettings.gamepadOpenButton < 0) gSettings.gamepadOpenButton = 0;
            if (gSettings.gamepadOpenButton > 12) gSettings.gamepadOpenButton = 12;
            if (gSettings.iconFilter < 0) gSettings.iconFilter = 0;
            if (gSettings.iconFilter > 1) gSettings.iconFilter = 1;
            if (gSettings.ringFeather < 0.0f) gSettings.ringFeather = 0.0f;
            if (gSettings.ringFeather > 8.0f) gSettings.ringFeather = 8.0f;

            // 纯 INI 读取武器名字，自适应 CP_ACP / CP_UTF8，无内置备用名
            for (int i = 0; i <= MAX_WEAPON_TYPE; ++i) {
                char key[16];
                sprintf_s(key, "Weapon%02d", i);
                std::string text = ini.ReadString("names", key, "");
                if (!text.empty()) {
                    int wlen = MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, NULL, 0);
                    if (wlen > 0) {
                        std::vector<wchar_t> wbuf(wlen);
                        MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, wbuf.data(), wlen);
                        gWeaponNames[i] = wbuf.data();
                    }
                    else {
                        wlen = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, NULL, 0);
                        if (wlen > 0) {
                            std::vector<wchar_t> wbuf(wlen);
                            MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wbuf.data(), wlen);
                            gWeaponNames[i] = wbuf.data();
                        }
                        else {
                            gWeaponNames[i] = L"";
                        }
                    }
                }
                else {
                    gWeaponNames[i] = L"";
                }
            }

            InstallHooks();
            InitGamepad();
            };

        Events::gameProcessEvent += [] {
            ProcessWheel();
            };

        Events::drawHudEvent += [] {
            DrawWheel();
            };

        Events::shutdownRwEvent.before += [] {
            if (gSlowMotionActive) {
                CTimer::ms_fTimeScale = gSavedTimeScale;
                gSlowMotionActive = false;
            }
            gWheelOpen = false;
            FreeWeaponIcons();
            };
    }
} gLSDCXX_WeaponWheelVC;
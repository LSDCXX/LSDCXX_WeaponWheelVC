// LSDCXX_WeaponWheelVC — GTA Vice City weapon wheel ASI (Plugin-SDK)

#include <plugin.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include <windows.h>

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

using namespace plugin;

// ---------------------------------------------------------------------------
// Lightweight XInput dynamic loader (no extra .lib required)
// ---------------------------------------------------------------------------
namespace {
    struct XINPUT_GAMEPAD_RAW {
        WORD wButtons;
        BYTE bLeftTrigger;
        BYTE bRightTrigger;
        SHORT sThumbLX;
        SHORT sThumbLY;
        SHORT sThumbRX;
        SHORT sThumbRY;
    };

    struct XINPUT_STATE_RAW {
        DWORD dwPacketNumber;
        XINPUT_GAMEPAD_RAW Gamepad;
    };

    constexpr WORD XINPUT_BTN_DPAD_UP = 0x0001;
    constexpr WORD XINPUT_BTN_DPAD_DOWN = 0x0002;
    constexpr WORD XINPUT_BTN_DPAD_LEFT = 0x0004;
    constexpr WORD XINPUT_BTN_DPAD_RIGHT = 0x0008;
    constexpr WORD XINPUT_BTN_START = 0x0010;
    constexpr WORD XINPUT_BTN_BACK = 0x0020;
    constexpr WORD XINPUT_BTN_LEFT_SHOULDER = 0x0100;
    constexpr WORD XINPUT_BTN_RIGHT_SHOULDER = 0x0200;
    constexpr WORD XINPUT_BTN_A = 0x1000;
    constexpr WORD XINPUT_BTN_B = 0x2000;
    constexpr WORD XINPUT_BTN_X = 0x4000;
    constexpr WORD XINPUT_BTN_Y = 0x8000;

    typedef DWORD(WINAPI* PFN_XInputGetState)(DWORD dwUserIndex, XINPUT_STATE_RAW* pState);
    static PFN_XInputGetState gFnXInputGetState = nullptr;
    static bool gXInputTried = false;

    static bool PollXInput(XINPUT_STATE_RAW& outState)
    {
        if (!gXInputTried) {
            gXInputTried = true;
            const char* dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
            for (const char* dll : dlls) {
                HMODULE mod = LoadLibraryA(dll);
                if (mod) {
                    gFnXInputGetState = reinterpret_cast<PFN_XInputGetState>(
                        GetProcAddress(mod, "XInputGetState"));
                    if (gFnXInputGetState)
                        break;
                }
            }
        }
        if (!gFnXInputGetState)
            return false;

        for (DWORD idx = 0; idx < 4; ++idx) {
            ZeroMemory(&outState, sizeof(outState));
            if (gFnXInputGetState(idx, &outState) == ERROR_SUCCESS)
                return true;
        }
        return false;
    }
}

// ---------------------------------------------------------------------------
// Configurable Gamepad Button IDs & Parser
// ---------------------------------------------------------------------------
enum ePadButtonId {
    PAD_BTN_NONE = 0,
    PAD_BTN_LB,
    PAD_BTN_RB,
    PAD_BTN_LT,
    PAD_BTN_RT,
    PAD_BTN_A,
    PAD_BTN_B,
    PAD_BTN_X,
    PAD_BTN_Y,
    PAD_BTN_BACK,
    PAD_BTN_START,
    PAD_BTN_DPAD_UP,
    PAD_BTN_DPAD_DOWN,
    PAD_BTN_DPAD_LEFT,
    PAD_BTN_DPAD_RIGHT,
    PAD_BTN_MAX = PAD_BTN_DPAD_RIGHT
};

static std::string TrimAndUpper(const std::string& raw)
{
    size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start])))
        ++start;
    size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1])))
        --end;

    std::string out;
    out.reserve(end - start);
    for (size_t i = start; i < end; ++i)
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(raw[i]))));
    return out;
}

static int ParsePadButtonConfig(CIniReader& ini, const char* key, int defaultBtn)
{
    std::string val = TrimAndUpper(ini.ReadString("configs", key, ""));
    if (val.empty())
        return defaultBtn;

    bool allDigits = true;
    for (char c : val) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            allDigits = false;
            break;
        }
    }
    if (allDigits) {
        int num = std::atoi(val.c_str());
        if (num >= PAD_BTN_NONE && num <= PAD_BTN_MAX)
            return num;
        return defaultBtn;
    }

    if (val == "NONE" || val == "OFF" || val == "DISABLED") return PAD_BTN_NONE;
    if (val == "LB" || val == "L1" || val == "LEFT_SHOULDER") return PAD_BTN_LB;
    if (val == "RB" || val == "R1" || val == "RIGHT_SHOULDER") return PAD_BTN_RB;
    if (val == "LT" || val == "L2" || val == "LEFT_TRIGGER") return PAD_BTN_LT;
    if (val == "RT" || val == "R2" || val == "RIGHT_TRIGGER") return PAD_BTN_RT;
    if (val == "A" || val == "CROSS") return PAD_BTN_A;
    if (val == "B" || val == "CIRCLE") return PAD_BTN_B;
    if (val == "X" || val == "SQUARE") return PAD_BTN_X;
    if (val == "Y" || val == "TRIANGLE") return PAD_BTN_Y;
    if (val == "BACK" || val == "SELECT" || val == "VIEW") return PAD_BTN_BACK;
    if (val == "START" || val == "MENU") return PAD_BTN_START;
    if (val == "DPAD_UP" || val == "UP" || val == "D_UP") return PAD_BTN_DPAD_UP;
    if (val == "DPAD_DOWN" || val == "DOWN" || val == "D_DOWN") return PAD_BTN_DPAD_DOWN;
    if (val == "DPAD_LEFT" || val == "LEFT" || val == "D_LEFT") return PAD_BTN_DPAD_LEFT;
    if (val == "DPAD_RIGHT" || val == "RIGHT" || val == "D_RIGHT") return PAD_BTN_DPAD_RIGHT;

    return defaultBtn;
}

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
    int gamepadOpenButton = PAD_BTN_LB;
    int gamepadPrevButton = PAD_BTN_DPAD_UP;
    int gamepadNextButton = PAD_BTN_DPAD_DOWN;
    int gamepadInvertVertical = 0;
    float gamepadDeadzone = 0.25f;
    float gamepadStickSpeed = 0.20f;
    int gamepadTriggerThreshold = 80;
    float wheelRadius = 280.0f;
    float wheelInnerRadius = 110.0f;
    float selectDeadzone = 30.0f;
    float iconScale = 1.0f;
    int iconFilter = 1;
    float ringFeather = 1.6f;
};

static Settings gSettings;

static bool gWheelOpen = false;
static bool gWheelHeld = false;
static float gAimX = 0.0f;
static float gAimY = 0.0f;
static int gSelectedSlot = 0;
static int gOpenSlot = 0;
static int gLockedWeaponSlot = -1;
static eWeaponType gSlotWeaponSnapshot[10] = {};
static bool gSnapshotInitialized = false;
static int gSlotSwitchDebounce = 0;
static float gSavedTimeScale = 1.0f;
static bool gSlowMotionActive = false;
static float gSavedMouseAccelH = 0.0f;
static float gSavedMouseAccelV = 0.0f;
static bool gMouseAccelLocked = false;

static bool gPadAimActive = false;
static float gPadAimX = 0.0f;
static float gPadAimY = 0.0f;
static bool gPadPrevHeld = false;
static bool gPadNextHeld = false;
static int gPadStepCooldown = 0;
static int gPadOpenBlockFrames = 0;

static void LoadWeaponIcons();
static void FreeWeaponIcons();

static constexpr int MAX_SLOTS = 10;
static constexpr int MAX_WEAPON_TYPE = 36;
static constexpr float PI_F = 3.14159265f;

struct SlotInfo {
    int slot;
    eWeaponType type;
    unsigned int ammo;
    bool hasWeapon;
};

static CSprite2d gWeaponIcons[MAX_WEAPON_TYPE + 1];
static bool gIconsTried = false;
static bool gIconsReady = false;
static std::wstring gWeaponNames[MAX_WEAPON_TYPE + 1];

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static bool IsCutsceneActive()
{
    if (Pads[0].DisablePlayerControls != 0)
        return true;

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

static bool IsMeleeWeaponType(eWeaponType type)
{
    return type >= WEAPONTYPE_BRASSKNUCKLE && type <= WEAPONTYPE_CHAINSAW;
}

static bool IsSpecialToolType(eWeaponType type)
{
    return type == WEAPONTYPE_DETONATOR || type == WEAPONTYPE_CAMERA;
}

static bool WeaponHasAmmo(const CWeapon& weapon)
{
    return weapon.m_nAmmoTotal > 0 || weapon.m_nAmmoInClip > 0;
}

static bool IsSlotUsable(const CWeapon& weapon)
{
    const eWeaponType type = weapon.m_eWeaponType;

    if (type == WEAPONTYPE_UNARMED)
        return false;
    if (static_cast<unsigned int>(type) > MAX_WEAPON_TYPE)
        return false;
    if (type == WEAPONTYPE_ROCKET || type == WEAPONTYPE_HELICANNON)
        return false;
    if (IsMeleeWeaponType(type) || IsSpecialToolType(type))
        return true;

    return WeaponHasAmmo(weapon);
}

static void SyncWeaponSnapshot(CPlayerPed* player)
{
    if (!player)
        return;
    for (int i = 0; i < MAX_SLOTS; ++i) {
        gSlotWeaponSnapshot[i] = player->m_aWeapons[i].m_eWeaponType;
    }
    gSnapshotInitialized = true;
}

static void ForceEquipSlot(CPlayerPed* player, int targetSlot)
{
    if (!player || targetSlot < 0 || targetSlot >= MAX_SLOTS)
        return;

    gLockedWeaponSlot = targetSlot;
    if (player->m_nCurrentWeapon != targetSlot) {
        player->SetCurrentWeapon(targetSlot);
        player->MakeChangesForNewWeapon(targetSlot);
    }
    player->m_nSelectedWepSlot = static_cast<unsigned char>(targetSlot);
    SyncWeaponSnapshot(player);

    if (targetSlot == 2 && player->m_aWeapons[2].m_eWeaponType == WEAPONTYPE_DETONATOR_GRENADE) {
        player->m_aWeapons[2].m_eWeaponState = WEAPONSTATE_READY;
    }
}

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

        if (slot == player->m_nCurrentWeapon || slot == gLockedWeaponSlot)
            currentWasRemoved = true;
    }

    if (currentWasRemoved) {
        int best = 0;
        for (int slot = MAX_SLOTS - 1; slot >= 1; --slot) {
            if (IsSlotUsable(player->m_aWeapons[slot])) {
                best = slot;
                break;
            }
        }
        ForceEquipSlot(player, best);
    }
}

static void ClearDirectionalCycleInputs()
{
    if (!gSettings.disableVanillaWeaponSwitch || FrontEndMenuManager.m_bMenuActive)
        return;

    CPad::NewMouseControllerState.wheelUp = 0;
    CPad::NewMouseControllerState.wheelDown = 0;
    CPad::PCTempMouseControllerState.wheelUp = 0;
    CPad::PCTempMouseControllerState.wheelDown = 0;

    if (!gWheelOpen) {
        Pads[0].NewState.DPadLeft = 0;
        Pads[0].NewState.DPadRight = 0;
    }
}

static void EnforceWeaponLock()
{
    CPlayerPed* player = FindPlayerPed();
    if (!player || player->m_ePedState == PEDSTATE_DIE || player->m_ePedState == PEDSTATE_DEAD)
        return;

    if (!gSnapshotInitialized) {
        SyncWeaponSnapshot(player);
        gLockedWeaponSlot = player->m_nCurrentWeapon;
    }

    if (gWheelOpen) {
        int holdSlot = (gOpenSlot >= 0 && gOpenSlot < MAX_SLOTS) ? gOpenSlot : player->m_nCurrentWeapon;
        if (player->m_nSelectedWepSlot != static_cast<unsigned char>(holdSlot)) {
            player->m_nSelectedWepSlot = static_cast<unsigned char>(holdSlot);
        }
        return;
    }

    if (!gSettings.disableVanillaWeaponSwitch) {
        gLockedWeaponSlot = player->m_nCurrentWeapon;
        SyncWeaponSnapshot(player);
        return;
    }

    int newlyPickedSlot = -1;
    for (int i = 1; i < MAX_SLOTS; ++i) {
        eWeaponType curType = player->m_aWeapons[i].m_eWeaponType;
        if (curType != gSlotWeaponSnapshot[i] && curType != WEAPONTYPE_UNARMED) {
            newlyPickedSlot = i;
        }
        gSlotWeaponSnapshot[i] = curType;
    }
    gSlotWeaponSnapshot[0] = player->m_aWeapons[0].m_eWeaponType;

    if (newlyPickedSlot != -1 && player->m_nCurrentWeapon == newlyPickedSlot) {
        gLockedWeaponSlot = newlyPickedSlot;
        player->m_nSelectedWepSlot = static_cast<unsigned char>(newlyPickedSlot);
        return;
    }

    if (gLockedWeaponSlot < 0 || gLockedWeaponSlot >= MAX_SLOTS) {
        gLockedWeaponSlot = player->m_nCurrentWeapon;
    }

    if (gLockedWeaponSlot != 0 && player->m_aWeapons[gLockedWeaponSlot].m_eWeaponType == WEAPONTYPE_UNARMED) {
        gLockedWeaponSlot = player->m_nCurrentWeapon;
    }

    if (player->m_nSelectedWepSlot != static_cast<unsigned char>(gLockedWeaponSlot)) {
        player->m_nSelectedWepSlot = static_cast<unsigned char>(gLockedWeaponSlot);
    }

    if (player->m_nCurrentWeapon != gLockedWeaponSlot) {
        player->SetCurrentWeapon(gLockedWeaponSlot);
        player->MakeChangesForNewWeapon(gLockedWeaponSlot);
    }
}

static void CollectSlots(CPlayerPed* player, std::vector<SlotInfo>& out)
{
    out.clear();

    for (int slot = 0; slot < MAX_SLOTS; ++slot) {
        CWeapon& weapon = player->m_aWeapons[slot];
        eWeaponType type = weapon.m_eWeaponType;
        const bool isUnarmedSlot = (slot == 0);

        if (type == WEAPONTYPE_ROCKET || type == WEAPONTYPE_HELICANNON)
            continue;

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
    if (count <= 0)
        return 0;
    float a = angleDeg;
    while (a < 0.0f) a += 360.0f;
    while (a >= 360.0f) a -= 360.0f;
    int idx = static_cast<int>(a / (360.0f / static_cast<float>(count)));
    if (idx >= count) idx = count - 1;
    if (idx < 0) idx = 0;
    return idx;
}

static void SetAimForSlotIndex(int idx, int count)
{
    if (count <= 0)
        return;
    if (idx < 0) idx = 0;
    if (idx >= count) idx = count - 1;

    const float sector = 360.0f / static_cast<float>(count);
    const float centerAngleDeg = sector * (static_cast<float>(idx) + 0.5f);
    const float rad = centerAngleDeg * (PI_F / 180.0f);
    const float radius = (std::fmax)(gSettings.selectDeadzone + 20.0f, gSettings.wheelRadius * 0.65f);

    gAimX = radius * std::sin(rad);
    gAimY = -radius * std::cos(rad);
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
    if (targetSlot != 0 && !IsSlotUsable(player->m_aWeapons[targetSlot]))
        return;

    ForceEquipSlot(player, targetSlot);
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
    gOpenSlot = player->m_nCurrentWeapon;
    gLockedWeaponSlot = gOpenSlot;
    gAimX = 0.0f;
    gAimY = 0.0f;
    gSlotSwitchDebounce = 0;
    gPadAimActive = false;
    gPadAimX = 0.0f;
    gPadAimY = 0.0f;
    gPadPrevHeld = false;
    gPadNextHeld = false;
    gPadStepCooldown = 0;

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
    gPadAimActive = false;
    gPadPrevHeld = false;
    gPadNextHeld = false;
    gPadStepCooldown = 0;
    gSlotSwitchDebounce = 0;
    UnlockCameraMouse();

    if (gSlowMotionActive) {
        CTimer::ms_fTimeScale = gSavedTimeScale;
        gSlowMotionActive = false;
    }

    if (applySelection)
        ApplySelectedWeapon();
}

// ---------------------------------------------------------------------------
// Gamepad Button Evaluation (INI Configurable)
// ---------------------------------------------------------------------------
static bool IsPadButtonPressed(int buttonId)
{
    if (buttonId <= PAD_BTN_NONE || buttonId > PAD_BTN_MAX)
        return false;

    const BYTE trigThresh = static_cast<BYTE>(std::clamp(gSettings.gamepadTriggerThreshold, 1, 255));

    XINPUT_STATE_RAW xi{};
    if (PollXInput(xi)) {
        const WORD b = xi.Gamepad.wButtons;
        switch (buttonId) {
        case PAD_BTN_LB:         return (b & XINPUT_BTN_LEFT_SHOULDER) != 0;
        case PAD_BTN_RB:         return (b & XINPUT_BTN_RIGHT_SHOULDER) != 0;
        case PAD_BTN_LT:         return xi.Gamepad.bLeftTrigger >= trigThresh;
        case PAD_BTN_RT:         return xi.Gamepad.bRightTrigger >= trigThresh;
        case PAD_BTN_A:          return (b & XINPUT_BTN_A) != 0;
        case PAD_BTN_B:          return (b & XINPUT_BTN_B) != 0;
        case PAD_BTN_X:          return (b & XINPUT_BTN_X) != 0;
        case PAD_BTN_Y:          return (b & XINPUT_BTN_Y) != 0;
        case PAD_BTN_BACK:       return (b & XINPUT_BTN_BACK) != 0;
        case PAD_BTN_START:      return (b & XINPUT_BTN_START) != 0;
        case PAD_BTN_DPAD_UP:    return (b & XINPUT_BTN_DPAD_UP) != 0;
        case PAD_BTN_DPAD_DOWN:  return (b & XINPUT_BTN_DPAD_DOWN) != 0;
        case PAD_BTN_DPAD_LEFT:  return (b & XINPUT_BTN_DPAD_LEFT) != 0;
        case PAD_BTN_DPAD_RIGHT: return (b & XINPUT_BTN_DPAD_RIGHT) != 0;
        default:                 return false;
        }
    }

    const CControllerState& st = Pads[0].NewState;
    switch (buttonId) {
    case PAD_BTN_LB:         return st.LeftShoulder1 != 0;
    case PAD_BTN_RB:         return st.RightShoulder1 != 0;
    case PAD_BTN_LT:         return st.LeftShoulder2 != 0;
    case PAD_BTN_RT:         return st.RightShoulder2 != 0;
    case PAD_BTN_A:          return st.ButtonCross != 0;
    case PAD_BTN_B:          return st.ButtonCircle != 0;
    case PAD_BTN_X:          return st.ButtonSquare != 0;
    case PAD_BTN_Y:          return st.ButtonTriangle != 0;
    case PAD_BTN_BACK:       return st.Select != 0;
    case PAD_BTN_START:      return st.Start != 0;
    case PAD_BTN_DPAD_UP:    return st.DPadUp != 0;
    case PAD_BTN_DPAD_DOWN:  return st.DPadDown != 0;
    case PAD_BTN_DPAD_LEFT:  return st.DPadLeft != 0;
    case PAD_BTN_DPAD_RIGHT: return st.DPadRight != 0;
    default:                 return false;
    }
}

static bool IsGamepadWheelButtonDown()
{
    if (!gSettings.enableGamepad)
        return false;
    if (gPadOpenBlockFrames > 0)
        return false;

    return IsPadButtonPressed(gSettings.gamepadOpenButton);
}

static void ReadGamepadStick()
{
    gPadAimActive = false;
    if (!gSettings.enableGamepad || !gWheelOpen)
        return;

    float nx = 0.0f;
    float ny = 0.0f;

    XINPUT_STATE_RAW xi{};
    if (PollXInput(xi)) {
        nx = static_cast<float>(xi.Gamepad.sThumbRX) / 32768.0f;
        ny = static_cast<float>(xi.Gamepad.sThumbRY) / 32768.0f;
    }
    else {
        const CControllerState& state = Pads[0].NewState;
        nx = static_cast<float>(state.RightStickX) / 128.0f;
        ny = static_cast<float>(state.RightStickY) / 128.0f;
    }

    if (gSettings.gamepadInvertVertical)
        ny = -ny;

    const float magnitude = std::sqrt(nx * nx + ny * ny);
    const float deadzone = gSettings.gamepadDeadzone;
    if (magnitude < deadzone || magnitude < 0.0001f)
        return;

    const float clamped = (magnitude > 1.0f) ? 1.0f : magnitude;
    const float t = (clamped - deadzone) / (1.0f - deadzone);
    const float targetLen = gSettings.wheelRadius * 1.15f * ((t < 0.0f) ? 0.0f : t);

    const float targetX = (nx / magnitude) * targetLen;
    const float targetY = -(ny / magnitude) * targetLen;

    float alpha = gSettings.gamepadStickSpeed;
    if (alpha < 0.03f) alpha = 0.03f;
    if (alpha > 1.0f) alpha = 1.0f;

    gPadAimX = gAimX + (targetX - gAimX) * alpha;
    gPadAimY = gAimY + (targetY - gAimY) * alpha;

    const float maxStep = (std::fmax)(5.0f, gSettings.wheelRadius * 0.24f * alpha);
    float dx = gPadAimX - gAimX;
    float dy = gPadAimY - gAimY;
    float stepDist = std::sqrt(dx * dx + dy * dy);
    if (stepDist > maxStep && stepDist > 0.0001f) {
        gPadAimX = gAimX + (dx / stepDist) * maxStep;
        gPadAimY = gAimY + (dy / stepDist) * maxStep;
    }

    gPadAimActive = true;
}

// ---------------------------------------------------------------------------
// Input & Selection
// ---------------------------------------------------------------------------
static bool IsPrimaryKeyDown()
{
    if (FrontEndMenuManager.m_bMenuActive)
        return false;

    if (gSettings.primaryKey > 0 && (GetAsyncKeyState(gSettings.primaryKey) & 0x8000))
        return true;
    if (gSettings.secondaryKey > 0 && (GetAsyncKeyState(gSettings.secondaryKey) & 0x8000))
        return true;
    return IsGamepadWheelButtonDown();
}

static void SetSelectedSlotWithDebounce(int candidateSlot)
{
    if (candidateSlot == gSelectedSlot) {
        if (gSlotSwitchDebounce > 0)
            --gSlotSwitchDebounce;
        return;
    }

    if (gSlotSwitchDebounce > 0) {
        --gSlotSwitchDebounce;
        return;
    }

    gSelectedSlot = candidateSlot;
    gSlotSwitchDebounce = 3;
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

    if (gSelectedSlot >= count)
        gSelectedSlot = count - 1;
    if (gSelectedSlot < 0)
        gSelectedSlot = 0;

    if (gPadStepCooldown > 0)
        --gPadStepCooldown;

    ReadGamepadStick();
    if (gPadAimActive) {
        gAimX = gPadAimX;
        gAimY = gPadAimY;
    }

    if (gSettings.enableGamepad) {
        const bool prevDown = IsPadButtonPressed(gSettings.gamepadPrevButton);
        const bool nextDown = IsPadButtonPressed(gSettings.gamepadNextButton);

        if (prevDown && (!gPadPrevHeld || gPadStepCooldown == 0)) {
            int nextIdx = (gSelectedSlot - 1 + count) % count;
            gSelectedSlot = nextIdx;
            gSlotSwitchDebounce = 3;
            SetAimForSlotIndex(nextIdx, count);
            gPadStepCooldown = 8;
            gPadPrevHeld = prevDown;
            gPadNextHeld = nextDown;
            return;
        }
        else if (nextDown && (!gPadNextHeld || gPadStepCooldown == 0)) {
            int nextIdx = (gSelectedSlot + 1) % count;
            gSelectedSlot = nextIdx;
            gSlotSwitchDebounce = 3;
            SetAimForSlotIndex(nextIdx, count);
            gPadStepCooldown = 8;
            gPadPrevHeld = prevDown;
            gPadNextHeld = nextDown;
            return;
        }
        gPadPrevHeld = prevDown;
        gPadNextHeld = nextDown;
    }
    else {
        gPadPrevHeld = false;
        gPadNextHeld = false;
    }

    float len = std::sqrt(gAimX * gAimX + gAimY * gAimY);
    if (len < gSettings.selectDeadzone) {
        if (gSlotSwitchDebounce > 0)
            --gSlotSwitchDebounce;
        return;
    }

    float angleDeg = std::atan2(gAimX, -gAimY) * (180.0f / PI_F);
    int candidate = SlotFromAngle(angleDeg, count);
    SetSelectedSlotWithDebounce(candidate);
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
        char path[MAX_PATH] = {};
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
        return k * k * (3.0f - 2.0f * k);
        };

    for (int i = 0; i < steps; ++i) {
        const float t0 = taper(stepDeg * static_cast<float>(i));
        const float t1 = taper(stepDeg * static_cast<float>(i + 1));

        const float d0 = (a0Deg + stepDeg * static_cast<float>(i)) * (PI_F / 180.0f);
        const float d1 = (a0Deg + stepDeg * static_cast<float>(i + 1)) * (PI_F / 180.0f);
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

static void DrawRwSpoke(float cx, float cy, float r0, float r1,
    float angleDeg, float halfThick, CRGBA color)
{
    const float a = angleDeg * (PI_F / 180.0f);
    const float dx = std::cos(a);
    const float dy = std::sin(a);
    const float nx = -dy * halfThick;
    const float ny = dx * halfThick;

    RwIm2DVertex verts[4];
    Set2DVertex(verts[0], cx + r0 * dx - nx, cy + r0 * dy - ny, color);
    Set2DVertex(verts[1], cx + r1 * dx - nx, cy + r1 * dy - ny, color);
    Set2DVertex(verts[2], cx + r0 * dx + nx, cy + r0 * dy + ny, color);
    Set2DVertex(verts[3], cx + r1 * dx + nx, cy + r1 * dy + ny, color);

    SetRw2DState();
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
    if (gSelectedSlot < 0)
        gSelectedSlot = 0;

    const float cx = SCREEN_COORD_CENTER_X;
    const float cy = SCREEN_COORD_CENTER_Y;
    const float r0 = SCREEN_MULTIPLIER(gSettings.wheelInnerRadius);
    const float r1 = SCREEN_MULTIPLIER(gSettings.wheelRadius);
    const float px = SCREEN_MULTIPLIER(gSettings.ringFeather);

    if (gSettings.enableBackgroundBlur) {
        DrawRwRectGradient(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT * 0.5f,
            CRGBA(8, 3, 20, 92), CRGBA(14, 6, 32, 138));
        DrawRwRectGradient(0.0f, SCREEN_HEIGHT * 0.5f, SCREEN_WIDTH, SCREEN_HEIGHT,
            CRGBA(14, 6, 32, 138), CRGBA(5, 2, 14, 96));
        DrawRwDiscSoft(cx, cy, r1 * 1.65f, 96,
            CRGBA(18, 9, 36, 110), CRGBA(8, 4, 18, 0), r1 * 0.70f);
    }
    else {
        CSprite2d::DrawRect(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT), CRGBA(8, 4, 18, 82));
    }
    CSprite2d::SetRecipNearClip();

    const float sector = 360.0f / static_cast<float>(count);
    const float spokeHalf = SCREEN_MULTIPLIER(1.1f);

    DrawRwRingSoftGrad(cx, cy, r0, r1, 0.0f, 360.0f, 96,
        CRGBA(18, 12, 32, 178), CRGBA(36, 24, 56, 208), px, 0.0f);

    DrawRwRingSoftGrad(cx, cy, r1, r1 + SCREEN_MULTIPLIER(14.0f), 0.0f, 360.0f, 96,
        CRGBA(6, 3, 12, 145), ScaleAlpha(CRGBA(6, 3, 12, 145), 0.0f), px, 0.0f);

    {
        const float a0 = -90.0f + sector * static_cast<float>(gSelectedSlot);
        const float a1 = a0 + sector;

        DrawRwRingSoftGrad(cx, cy, r0, r1, a0, a1, 24,
            CRGBA(255, 190, 240, 68), CRGBA(255, 220, 250, 112), px, 2.5f);

        DrawRwRingSoftGrad(cx, cy, r1 - SCREEN_MULTIPLIER(18.0f), r1, a0, a1, 24,
            ScaleAlpha(CRGBA(255, 215, 245, 0), 0.0f), CRGBA(255, 232, 252, 156), px, 3.0f);
    }

    DrawRwDiscSoft(cx, cy, r0, 96, CRGBA(14, 9, 24, 218), CRGBA(7, 4, 13, 228), px);

    for (int i = 0; i < count; ++i) {
        const float ang = -90.0f + sector * static_cast<float>(i);
        DrawRwSpokeSoft(cx, cy, r0, r1, ang, spokeHalf, CRGBA(255, 175, 235, 68));
    }

    DrawRwRingSoft(cx, cy, r0 - SCREEN_MULTIPLIER(1.5f), r0 + SCREEN_MULTIPLIER(1.5f),
        0.0f, 360.0f, 96, CRGBA(255, 175, 235, 162), px, 0.0f);
    DrawRwRingSoft(cx, cy, r1 - SCREEN_MULTIPLIER(1.5f), r1 + SCREEN_MULTIPLIER(1.5f),
        0.0f, 360.0f, 96, CRGBA(255, 175, 235, 182), px, 0.0f);

    for (int i = 0; i < count; ++i) {
        float a0 = -90.0f + sector * static_cast<float>(i);
        float a1 = a0 + sector;
        const bool selected = (i == gSelectedSlot);
        const SlotInfo& info = slots[i];

        const float midDeg = (a0 + a1) * 0.5f;
        const float midRad = midDeg * (PI_F / 180.0f);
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

    if (!slots.empty()) {
        const SlotInfo& sel = slots[gSelectedSlot];
        const wchar_t* name = GetWeaponDisplayName(sel.type);
        bool hasAmmo = gSettings.showAmmo && sel.hasWeapon && sel.type != WEAPONTYPE_UNARMED && sel.ammo > 0;

        BeginText();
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
    ClearDirectionalCycleInputs();

    const bool wheelNotch = CPad::NewMouseControllerState.wheelUp != 0
        || CPad::NewMouseControllerState.wheelDown != 0
        || CPad::PCTempMouseControllerState.wheelUp != 0
        || CPad::PCTempMouseControllerState.wheelDown != 0;
    if (wheelNotch)
        gPadOpenBlockFrames = 10;
    else if (gPadOpenBlockFrames > 0)
        --gPadOpenBlockFrames;

    if (!IsGameplayAllowed()) {
        if (gWheelOpen)
            CloseWheel(false);
        gWheelHeld = false;
        gPadPrevHeld = false;
        gPadNextHeld = false;
        gPadAimActive = false;
        gPadStepCooldown = 0;
        gSlotSwitchDebounce = 0;
        return;
    }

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

    ClearDirectionalCycleInputs();
    EnforceWeaponLock();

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
            gSettings.gamepadOpenButton = ParsePadButtonConfig(ini, "GamepadOpenButton", PAD_BTN_LB);
            gSettings.gamepadPrevButton = ParsePadButtonConfig(ini, "GamepadPrevButton", PAD_BTN_DPAD_UP);
            gSettings.gamepadNextButton = ParsePadButtonConfig(ini, "GamepadNextButton", PAD_BTN_DPAD_DOWN);
            gSettings.gamepadInvertVertical = ini.ReadInteger("configs", "GamepadInvertVertical", 0);
            gSettings.gamepadDeadzone = ini.ReadFloat("configs", "GamepadDeadzone", 0.25f);
            gSettings.gamepadStickSpeed = ini.ReadFloat("configs", "GamepadStickSpeed", 0.20f);
            gSettings.gamepadTriggerThreshold = ini.ReadInteger("configs", "GamepadTriggerThreshold", 80);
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
            if (gSettings.gamepadStickSpeed < 0.03f) gSettings.gamepadStickSpeed = 0.03f;
            if (gSettings.gamepadStickSpeed > 1.0f) gSettings.gamepadStickSpeed = 1.0f;
            gSettings.gamepadTriggerThreshold = std::clamp(gSettings.gamepadTriggerThreshold, 1, 255);
            if (gSettings.iconFilter < 0) gSettings.iconFilter = 0;
            if (gSettings.iconFilter > 1) gSettings.iconFilter = 1;
            if (gSettings.ringFeather < 0.0f) gSettings.ringFeather = 0.0f;
            if (gSettings.ringFeather > 8.0f) gSettings.ringFeather = 8.0f;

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
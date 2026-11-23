#pragma once
#include "sigscanner.h"
#include "game.h"
#include "logger.h"
#include "startup_symbol_policy.h"
#include "verified_portal_symbols.h"


struct Offset
{
    std::string moduleName;
    int offset = 0;
    uintptr_t address = 0;
    uintptr_t shootCaller = 0;
    std::string signature;
    int sigOffset = 0;

    explicit Offset(VerifiedPortalSymbols::Symbol symbol)
    {
        moduleName = symbol == VerifiedPortalSymbols::Symbol::ViewModelFov ? "client.dll" : "server.dll";
        const auto resolved = VerifiedPortalSymbols::ResolveLoaded(symbol);
        address = resolved.address;
        shootCaller = resolved.shootCaller;
        if (address) {
            offset = static_cast<int>(address - reinterpret_cast<uintptr_t>(GetModuleHandleA(moduleName.c_str())));
            Logger::Write(moduleName + " compatibility RVA " + std::to_string(offset) +
                " accepted: exact build SHA-256 and loaded-image witnesses verified.");
        }
    }

    Offset(std::string moduleName, int currentOffset, std::string signature, int sigOffset = 0)
        : Offset(std::move(moduleName), currentOffset, std::move(signature), {}, sigOffset) {}

    // A function whose code differs between the games keeps one signature per build:
    // the first that matches uniquely wins, each under the same unique-match rule.
    Offset(std::string moduleName, int currentOffset, std::string signature,
           std::vector<std::string> alternates, int sigOffset = 0)
    {
        this->moduleName = moduleName;
        this->offset = currentOffset;
        this->signature = signature;
        this->sigOffset = sigOffset;

        int newOffset = SigScanner::VerifyOffset(moduleName, currentOffset, signature, sigOffset);
        for (const auto &alternate : alternates) {
            if (newOffset != -1)
                break;
            newOffset = SigScanner::VerifyOffset(moduleName, currentOffset, alternate, sigOffset);
            if (newOffset != -1)
                this->signature = alternate;
        }
        if (newOffset > 0)
        {
            this->offset = newOffset;
        }

        if (newOffset == -1)
            return;

        this->address = (uintptr_t)GetModuleHandleA(moduleName.c_str()) + this->offset;
    }
};

class Offsets
{
public:
    VerifiedPortalSymbols::PlayerFields m_PlayerFields = VerifiedPortalSymbols::ResolveLoadedPlayerFields();
    VerifiedPortalSymbols::HeldObjectLayout m_HeldObjectLayout = VerifiedPortalSymbols::ResolveLoadedHeldObjectLayout();
    Offset RenderView =                  { "client.dll", 0x1F2120, "55 8B EC 83 EC 2C 53 56 8B F1 6A 00 8D 8E ? ? ? ? E8 ? ? ? ?" };
    Offset g_pClientMode =               { "client.dll", 0x28A600, "8B 0D ? ? ? ? 8B", 2 };
    Offset CalcViewModelView =           { "client.dll", 0x27D750, "55 8B EC 83 EC 34 53 8B D9 80 BB" };
    // Optional alignment group, identified offline in client.dll timestamp
    // 0x6AA07473. These are functions, not guessed entity-layout writes.
    Offset DrawViewModels = { "client.dll", 0x1F2090, "55 8B EC 81 EC 74 05 00 00 53 56 8B 75 08 57 8B F9 8B 0D ? ? ? ? 56 89 7D F4 E8" };
    Offset ViewmodelCalcView = { "client.dll", 0x51030, "55 8B EC 83 EC 74 8B 45 10 F3 0F 7E 00 53 56 8B F1 8B 48 08 8B 45 0C" };
    // cdecl: (C_BasePlayer *owner, Vector &origin, bool inverse), not thiscall.
    Offset FormatViewModelAttachment = { "client.dll", 0x951E0, "55 8B EC 8B 45 08 83 EC 28 53 56 57 33 FF 85 C0 74 20 50 E8" };
    Offset SetViewmodelLocalOrigin = { "client.dll", 0x6DB60, "55 8B EC 56 57 8B 7D 08 F3 0F 10 07 8B F1 0F 2E 86 A8 00 00 00" };
    Offset SetViewmodelLocalAngles = { "client.dll", 0x6DC40, "55 8B EC 56 57 8B 7D 08 F3 0F 10 07 8B F1 0F 2E 86 CC 00 00 00" };
    // In Portal Stories: Mel the function is the same; the one after its padding starts with a jmp.
    Offset ViewmodelScreenAspect = { "engine.dll", 0x7AB80, "55 8B EC 8B 45 0C 8B 4D 08 50 51 E8 ? ? ? ? 83 C4 08 5D C2 08 00 CC CC CC CC CC CC CC CC CC 55 8B EC E8",
        {"55 8B EC 8B 45 0C 8B 4D 08 50 51 E8 ? ? ? ? 83 C4 08 5D C2 08 00 CC CC CC CC CC CC CC CC CC E9"} };
    // Separate optional passive muzzle sampler, verified on the same client.
    // Model formatter: primary thiscall (zero-based attachment, matrix&), NOT
    // GetAttachment (which forces SetupBones). Lookup takes IClientRenderable
    // this = primary+4, as confirmed by native CreatePingPointer at 0x2808A3.
    Offset ViewmodelFormatAttachment = { "client.dll", 0x95470, "55 8B EC 8B 01 8B 90 94 03 00 00 83 EC 0C 56 FF D2 8B F0 85 F6 74 14" };
    Offset LookupViewmodelAttachment = { "client.dll", 0x514B0, "55 8B EC 51 8B 55 08 8B 81 C8 0D 00 00 52 E8 ? ? ? ? 8B E5 5D C2 04 00" };
    Offset GetViewmodelOwner = { "client.dll", 0x51720, "8B 89 D0 0D 00 00 83 F9 FF 74 1E 8B 15 ? ? ? ? 8B C1 25 FF FF 00 00 03 C0" };
    Offset GetViewmodelAbsOrigin = { "client.dll", 0x741D0, "56 8B F1 E8 ? ? ? ? 8D 86 9C 00 00 00 5E C3" };
    Offset GetViewmodelAbsAngles = { "client.dll", 0x741E0, "56 8B F1 E8 ? ? ? ? 8D 86 C0 00 00 00 5E C3" };
    // CClientShadowMgr::ComputeShadowDepthTextures and ::UnlockAllShadowDepthTextures (IClientShadowMgr
    // slots 45 and 30), the same code in all five games apart from the globals; see shadow_depth_reuse.h.
    Offset ComputeShadowDepthTextures = { "client.dll", 0xF1C60, "55 8B EC 81 EC 78 09 00 00 A1 ? ? ? ? 83 78 30 00 53 56 8B F1 57 89 75 FC 75 6A 8B 55 08 8D 8D 88 FE FF FF 51 6A 10 52 8B CE E8" };
    Offset UnlockAllShadowDepthTextures = { "client.dll", 0xEF160, "33 C0 39 81 6C 01 00 00 7E 19 8D 9B 00 00 00 00 8B 91 74 01 00 00 C6 04 10 00 40 3B 81 6C 01 00 00 7C ED 8B 0D ? ? ? ? 8B 01 8B 50 68 68 FF FF 00 00 FF D2 8B 0D ? ? ? ? 8B 01 8B 50 70 FF E2" };
    Offset CreateMove =                  { "client.dll", 0x27A440, "55 8B EC A1 ? ? ? ? 83 EC 0C 83 78 30 00 56 8B 75 0C 57 8B F9 74 43" };

    Offset WriteUsercmd =                { "client.dll", 0x1C2060, "55 8B EC A1 ? ? ? ? 83 78 30 00 53 8B 5D 0C 56 57" };
    Offset g_pppInput =                  { "client.dll", 0xD12A0, "8B 0D ? ? ? ? 8B 01 8B 50 68 FF E2", 2 };

    Offset ReadUserCmd =                 { "server.dll", 0x205100, "55 8B EC 53 8B 5D 10 56 57 8B 7D 0C 53" };
    Offset ProcessUsercmds =             { "server.dll", 0x170300, "55 8B EC B8 ? ? ? ? E8 ? ? ? ? 0F 57 C0 53 56 57 B9 ? ? ? ? 8D 85 ? ? ? ? 33 DB" }; //?
    Offset CBaseEntity_entindex =        { "server.dll", 0x39F00, "8B 41 1C 85 C0 75 01 C3 8B 0D ? ? ? ? 2B 41 58 C1 F8 04 C3 CC"};
    // Audited Portal-player override; the old short pattern finds unrelated methods.
    Offset EyePosition{VerifiedPortalSymbols::Symbol::EyePosition};

    // Include the six-argument variant's local stores: the shorter prefix also
    // matches a five-argument overload and can hook the wrong ABI.
    Offset PushRenderTargetAndViewport = { "materialsystem.dll", 0x2D5F0, "55 8B EC 83 EC 24 8B 45 08 8B 55 10 89 45 DC 33 C0" };
    Offset PopRenderTargetAndViewport =  { "materialsystem.dll", 0x2CE80, "56 8B F1 83 7E 4C 00" };

    //Offset TraceFirePortalClient =       { "client.dll", 0x3E0980, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 81 EC ? ? ? ? 56 57 8B F1 6A" };
    // Firing Portals
    Offset TraceFirePortalServer =       { "server.dll", 0x400D50, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 81 EC ? ? ? ? 56 57 8B F1 6A" };
    Offset CWeaponPortalgun_FirePortal = { "server.dll", 0x401370, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 81 EC ? ? ? ? 56 57 8B F9 89 7D EC E8 ? ? ? ?" };

    Offset VGui_Paint =                  { "engine.dll", 0x115CE0, "55 8B EC E8 ? ? ? ? 8B 10 8B C8 8B 52 38" };

    Offset PlayerPortalled = { "client.dll", 0x27C9D0, "55 8B EC 83 EC 78 53 56 8B D9 8B 0D ? ? ? ? 8B 01 8B 90 ? ? ? ? 57 33 FF 57 FF D2" };

    // Ingame UI
    Offset DrawSelf = { "client.dll", 0x12CC90, "55 8B EC 56 8B F1 80 BE ? ? ? ? ? 0F 84 ? ? ? ? 8B 0D" };
    Offset ClipTransform = { "client.dll", 0x1DD130, "55 8B EC 8B 0D ? ? ? ? 8B 01 8B 90 ? ? ? ? FF D2 8B 4D" };

    Offset VGui_GetClientDLLRootPanel = { "client.dll", 0x26EDF0, "8B 0D ? ? ? ? 8B 01 8B 90 ? ? ? ? FF D2 8B 04 85 ? ? ? ? 8B 48 04" };
    Offset g_pFullscreenRootPanel = { "client.dll", 0x26EE20, "A1 ? ? ? ? C3", 2 };

    //Offset GetActivePortalWeapon = { "client.dll", 0x2A8910, "8B 89 ? ? ? ? 83 F9 FF 74 1F 8B 15 ? ? ? ?" };

    Offset SetDrawOnlyForSplitScreenUser = { "client.dll", 0x17B9E0, "55 8B EC 8B 45 08 53 8B D9 3B 83 ? ? ? ? 74 55" };

    // Aim related
    Offset CHudCrosshair_ShouldDraw = { "client.dll", 0x141BE0, "57 8B F9 80 BF ? ? ? ? ? 74 04 32 C0 5F C3" };

    // VR Eyes
    Offset UTIL_Portal_FirstAlongRay = { "server.dll", 0x377200, "55 8B EC 8B 0D ? ? ? ? 85 C9 74 19 A1 ? ? ? ?" };
    Offset UTIL_IntersectRayWithPortal = { "server.dll", 0x376730, "55 8B EC 83 EC 48 56 8B 75 0C 85 F6 0F 84 ? ? ? ?" };
    Offset UTIL_Portal_AngleTransform = { "server.dll", 0x375CA0, "55 8B EC 8B 45 08 8B 4D 0C 83 EC 0C 50 51 8D 55 F4" };

    //Grababbles
    // Folded with another virtual method; the resolver also verifies the one
    // FirePortal return address permitted to change the result in its detour.
    Offset Weapon_ShootPosition{VerifiedPortalSymbols::Symbol::WeaponShootPosition};
    Offset UpdateObject = { "server.dll", 0x3CA010, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 81 EC ? ? ? ? 56 57 8B F9 8B 87 ? ? ? ? 89 BD" };
    Offset UpdateObjectVM = { "server.dll", 0x3CBB10, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 81 EC ? ? ? ? 56 57 8B F9 8B 87 ? ? ? ? 83 F8" };
    Offset EyeAngles = { "server.dll", 0x103A50, "55 8B EC 8B 81 ? ? ? ? 83 EC 60 56 57 8B 3D ? ? ? ? 83 F8 FF 74 1D" };
    // +use: CPortal_Player::PollForUseEntity(bool, CBaseEntity **, CPortal_Base2D **) and its client
    // twin. The client's pick travels in the usercmd and the server searches by itself only when
    // none came (PlayerUse, server 0x35F895). Both read EyePosition and EyeVectors.
    // The frame size and the player fields they test differ in Alive & Kicking, hence the
    // wildcards; the arguments and the stack cleanup (ret 0Ch) are the same.
    Offset ServerPollForUse = { "server.dll", 0x370FE0, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 83 EC ? 56 8B F1 80 BE ? ? ? ? 00 57 0F 85 ? ? ? ? A1 ? ? ? ? F3 0F 10 86" };
    Offset ClientPollForUse = { "client.dll", 0x2B0DF0, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 83 EC ? 56 8B F1 8B 8E ? ? ? ? 57 83 F9 FF 74 1F 8B 15 ? ? ? ? 8B C1" };
    // CPortal_Player::FindUseEntity(CPortal_Base2D **), the search PollForUseEntity runs after a
    // press. Called once a tick, not hooked, to show what a press would act on.
    Offset ServerFindUseEntity = { "server.dll", 0x36D890, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 81 EC 28 09 00 00 56 57 8D 85 44 FF FF FF 50 8B F1 6A 00 8D 4D ? 51 8B CE E8" };
    // What FindUseEntity itself calls, to check its pick against the gun's ray: server
    // UTIL_TraceLine(start, end, mask, ignore, collisionGroup, trace_t *) (cdecl) and
    // CCollisionProperty::CalcNearestPoint(const Vector &, Vector *) (thiscall on entity+0xE8).
    Offset ServerTraceLine = { "server.dll", 0x3C710, "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 83 EC 6C 56 8B 43 08 8B 4B 0C F3 0F 10 18 F3 0F 10 60 04 F3 0F 10 01 F3 0F 10 49 04" };
    Offset ServerCalcNearestPoint = { "server.dll", 0x11AC50, "55 8B EC 83 EC 18 56 8B F1 8B 4D 08 8D 45 F4 50 51 8B CE E8 ? ? ? ? 8D 55 E8 52 8D 45 F4 50 8D 4E 14 51 8D 56 08 52 E8 ? ? ? ? 8B 45 0C 83 C4 10 50 8D 4D E8 51 8B CE E8" };

    // For Portal gun VFX (do we really need all three??)
    Offset GetFOV = { "client.dll", 0x2772B0, "55 8B EC 51 56 8B F1 E8 ? ? ? ? D9 5D FC 8B 06 8B 90 ? ? ? ? 8B CE FF D2" };
    Offset GetDefaultFOV = { "client.dll", 0x279020, "A1 ? ? ? ? F3 0F 2C 40 ? C3" };
    Offset GetViewModelFOV{VerifiedPortalSymbols::Symbol::ViewModelFov};

    // Optional haptics group, identified offline in the verified client/server builds.
    // cdecl RumbleEffect(int splitSlot, int index, int data, int flags): target of the
    // Rumble user message, ahead of the joy_vibration/gamepad gate in CRumbleEffects.
    Offset RumbleEffect = { "client.dll", 0xBEF30, "55 8B EC 8B 45 14 8B 4D 10 8B 55 0C 50 8B 45 08 51 52 50 B9 ? ? ? ? E8 ? ? ? ? 5D C3 CC 55 8B EC 56 8B 75 08 56 E8" };
    // thiscall CPropButton::Press(CBaseEntity *activator). The signature pins the fields the
    // detour reads: locked flag +0x514 and the idle-sequence compare +0x3BC == +0x530.
    Offset PropButtonPress = { "server.dll", 0x3DBB50, "55 8B EC 56 8B F1 80 BE 14 05 00 00 00 74 1A 0F 57 C0 6A 00 51 F3 0F 11 04 24 68 ? ? ? ? E8 ? ? ? ? 5E 5D C2 04 00 8B 86 BC 03 00 00 3B 86 30 05 00 00 75" };
    // thiscall CPropFloorButton::Press/UnPress(CBaseEntity *activator), also reached from the
    // cube, ball and under-floor variants. The signatures pin the pressed flag at +0x6E0.
    Offset FloorButtonPress = { "server.dll", 0x3DEE80, "55 8B EC 56 57 8B F9 8B 87 E8 06 00 00 50 E8 ? ? ? ? 80 BF E0 06 00 00 01 74 2A" };
    Offset FloorButtonUnpress = { "server.dll", 0x3DEF10, "55 8B EC 56 57 8B F9 8B 87 E4 06 00 00 50 E8 ? ? ? ? 80 BF E0 06 00 00 00 74 2A" };

    // Game instructor hints (instructor_hints.h), all in client.dll:
    // CLocatorPanel::Paint and DrawTarget(CLocatorTarget *); GetHudSize(int &, int &),
    // behind ScreenWidth/ScreenHeight; cdecl GetVectorInScreenSpace(Vector, int &, int &,
    // const Vector *), called only by the locator; CLocatorTarget::SetBinding(const char *)
    // and UseBindingImage(char *icon, size_t) returning the key label.
    Offset LocatorPanelPaint = { "client.dll", 0x14CDF0, "55 8B EC 81 EC 9C 00 00 00 53 56 57 8B F9 83 CE FF 89 7D F4 39 B7 D0 01 00 00" };
    Offset LocatorDrawTarget = { "client.dll", 0x14BE70, "55 8B EC 51 56 8B 75 08 57 56 8B F9 E8 ? ? ? ? 84 C0 74 74" };
    Offset LocatorHudSize = { "client.dll", 0x1CC3B0, "55 8B EC 8B 55 0C 8B 0D ? ? ? ? 8B 01 8B 80 A8 00 00 00 52 8B 55 08 52 FF D0 5D C3" };
    Offset GetVectorInScreenSpace = { "client.dll", 0xDA1D0, "55 8B EC 8B 45 1C 83 EC 20 85 C0 74 2C F3 0F 10 00 F3 0F 58 45 08" };
    // Its frame is 0x160 bytes in Portal 2 and Alive & Kicking, 0x164 in Portal Stories: Mel.
    Offset LocatorSetBinding = { "client.dll", 0x149710, "55 8B EC 81 EC ? ? 00 00 53 56 8B F1 8B 0D ? ? ? ? 8B 01 8B 90 FC 01 00 00 57 FF D2 8B 0D" };
    // Alive & Kicking's build checks the binding count before querying the input system.
    Offset LocatorUseBindingImage = { "client.dll", 0x147C20, "55 8B EC 56 8B F1 8B 0D ? ? ? ? 8B 01 8B 90 FC 01 00 00 57 FF D2 8B 4E 38 8B F8 85 C9 7F 20",
        {"55 8B EC 56 8B 71 38 85 F6 7F ? 8B 45 0C 8B 4D 08 50 68 ? ? ? ? 51 E8 ? ? ? ? 83 C4 0C B8 ? ? ? ? 5E 5D C2 08 00 8B 41 2C 99 F7 FE"} };

    // Multiplayer
    Offset GetOwner = { "server.dll", 0xD7550, "8B 81 ? ? ? ? 83 F8 FF 74 23 8B 15 ? ? ? ?" };
    //Offset GetActiveWeapon = { "server.dll", 0xD3FD0, "8B 89 ? ? ? ? 83 F9 FF 74 1F 8B 15 ? ? ? ?" };

    bool Validate()
    {
        const struct Symbol { const char *name; const Offset *offset; } symbols[] = {
            { "RenderView", &RenderView }, { "CreateMove", &CreateMove },
            { "PlayerPortalled", &PlayerPortalled },
            { "TraceFirePortalServer", &TraceFirePortalServer },
            { "CWeaponPortalgun_FirePortal", &CWeaponPortalgun_FirePortal },
            { "CalcViewModelView", &CalcViewModelView },
            { "ProcessUsercmds", &ProcessUsercmds },
            { "ReadUsercmd", &ReadUserCmd }, { "WriteUsercmd", &WriteUsercmd },
            { "EyeAngles", &EyeAngles }, { "EyePosition", &EyePosition },
            { "Weapon_ShootPosition", &Weapon_ShootPosition },
            { "DrawSelf", &DrawSelf },
            { "ClipTransform", &ClipTransform },
            { "UpdateObject", &UpdateObject }, { "UpdateObjectVM", &UpdateObjectVM },
            { "GetDefaultFOV", &GetDefaultFOV }, { "GetFOV", &GetFOV },
            { "GetViewModelFOV", &GetViewModelFOV },
            { "SetDrawOnlyForSplitScreenUser", &SetDrawOnlyForSplitScreenUser },
            { "CHudCrosshair_ShouldDraw", &CHudCrosshair_ShouldDraw },
            { "CBaseEntity_entindex", &CBaseEntity_entindex },
            { "GetOwner", &GetOwner },
            { "UTIL_Portal_FirstAlongRay", &UTIL_Portal_FirstAlongRay },
            { "UTIL_IntersectRayWithPortal", &UTIL_IntersectRayWithPortal }
        };

        StartupSymbolStatus status;
        for (const auto &symbol : symbols) {
            const auto role = RoleForStartupSymbol(symbol.name);
            Logger::Write(std::string(symbol.name) + " ........ " +
                          (symbol.offset->address ? "OK" : "MISSING") +
                          (role == StartupSymbolRole::Required ? " [required]" : " [optional]"));
            InspectStartupSymbol(status, symbol.name, symbol.offset->address);
        }
        for (const auto &name : status.warnings)
            Logger::Write("Warning: " + name + " build or loaded-image verification failed; its VR hook is disabled.");
        Logger::Write(m_PlayerFields.viewOffsetZ && m_PlayerFields.flags ?
            "Player view-offset/flags fields verified; physical crouch available." :
            "Warning: player view-offset/flags fields unverified; physical crouch is disabled.");
        Logger::Write(m_HeldObjectLayout.entityList ?
            "Held object layout verified; held-object log and options available." :
            "Warning: held object layout unverified; held-object log and options are disabled.");
        return status.requiredAvailable;
    }
};

#include "hooks.h"
#include "viewmodel_alignment.h"
#include "game.h"
#include "texture.h"
#include "sdk.h"
#include "sdk_server.h"
#include "vr.h"
#include "offsets.h"
#include "logger.h"
#include "runtime_publication.h"
#include "hook_startup_rollback.h"
#include "aim_feedback.h"
#include "render_context_abi.h"
#include "reticle_telemetry.h"
#include "native_reticle.h"
#include "eye_hud.h"
#include "game_profile.h"
#include "portal_diagnostics.h"
#include "module_datamap.h"
#include "material_abi.h"
#include "stereo_random.h"
#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

static bool RuntimePublished()
{
    return Portal2VRRuntime::IsPublished(g_Game, Hooks::m_Game);
}

static bool ValidPlayerSlot(const Game *game, int index)
{
    return game && index > 0 && static_cast<size_t>(index) < game->m_PlayersVRInfo.size();
}

// Server entity belongs to the local VR player (listen server / single player).
static bool IsLocalPlayerEntity(void *entity)
{
    if (!entity || !Hooks::EntityIndex || !Hooks::m_Game->m_EngineClient) return false;
    const int localIndex = Hooks::m_Game->m_EngineClient->GetLocalPlayer();
    return localIndex > 0 && Hooks::EntityIndex(entity) == localIndex;
}
// Whose gun aims +use for this server player: the local headset, a remote VR
// player's networked controller, or nobody (the head, as in the flat game).
enum class UseAim { Head, Local, Remote };

static UseAim UseAimFor(void *serverPlayer)
{
    const VR *vr = Hooks::m_VR;
    if (!serverPlayer || !Hooks::EntityIndex || !Hooks::m_Game->m_EngineClient ||
        !vr->m_Config.controllerAimedUse)
        return UseAim::Head;
    const int index = Hooks::EntityIndex(serverPlayer);
    if (!ValidPlayerSlot(Hooks::m_Game, index))
        return UseAim::Head;
    if (index == Hooks::m_Game->m_EngineClient->GetLocalPlayer())
        return vr->m_IsVREnabled && vr->m_TrackingOutputValid && vr->m_RightControllerPose.valid ?
            UseAim::Local : UseAim::Head;
    return Hooks::m_Game->m_PlayersVRInfo[index].isUsingVR ? UseAim::Remote : UseAim::Head;
}

// Rebuilds the four movement key bits from the command's axes.
static void SetMovementButtons(CUserCmd *cmd)
{
    const auto held = TrackingSpace::ButtonsForAxes(cmd->forwardmove, cmd->sidemove);
    cmd->buttons &= ~(IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT);
    if (held.forward) cmd->buttons |= IN_FORWARD;
    if (held.back) cmd->buttons |= IN_BACK;
    if (held.left) cmd->buttons |= IN_MOVELEFT;
    if (held.right) cmd->buttons |= IN_MOVERIGHT;
}

static std::optional<PortalOrientation::Rotation> ReadPortalRotation(const void* portal)
{
    if (!portal)
        return std::nullopt;
    // C_Portal_Base2D::m_matrixThisToLinked: FIELD_VMATRIX at +0xDBC in the client datamap of
    // both Portal 2 and Alive & Kicking, and the field C_Portal_Player::PlayerPortalled itself
    // copies (lea ecx, [esi+0xDBC]). FromVMatrix still rejects anything that is not a rotation.
    constexpr std::uintptr_t kMatrixOffset = 0xDBC;
    const auto base = reinterpret_cast<std::uintptr_t>(portal);
    if (base > UINTPTR_MAX - kMatrixOffset - sizeof(VMatrix))
        return std::nullopt;
    const auto matrixAddress = base + kMatrixOffset;
    VMatrix matrix;
    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(matrixAddress),
                           &matrix, sizeof(matrix), &bytesRead) || bytesRead != sizeof(matrix))
        return std::nullopt;
    return PortalOrientation::Rotation::FromVMatrix(matrix);
}

// Issue #4 diagnostics (portal_diagnostics.h): logging only.
static PortalDiagnostics::Watch s_PortalWatch;
static const void *s_PortalWatchPlayer = nullptr;

static bool ReadGameMemory(const void *address, void *out, std::size_t size)
{
    SIZE_T bytesRead = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), address, out, size, &bytesRead) &&
        bytesRead == size;
}

// The player's local up and stick-camera fields, read once from client.dll's datamap.
static const PortalDiagnostics::PlayerLayout &PortalPlayerLayout(std::uintptr_t clientBase)
{
    static bool tried = false;
    static PortalDiagnostics::PlayerLayout layout;
    if (tried)
        return layout;
    tried = true;
    layout = PortalDiagnostics::FindPlayerLayout(ModuleDatamap::DataSections(clientBase));
    char text[160];
    if (layout.Valid())
        std::snprintf(text, sizeof(text), "Portal diagnostics: player local up at +0x%X, stick camera at +0x%X",
                      layout.localUp, layout.stickCamera);
    else
        std::snprintf(text, sizeof(text), "Portal diagnostics: player local up not found in client.dll's datamap");
    Logger::Write(text);
    return layout;
}

static void ReadPlayerPortalState(const void *player, PortalDiagnostics::Snapshot &state,
                                  std::uintptr_t clientBase, std::uint32_t viewOffsetField)
{
    const auto *base = static_cast<const unsigned char *>(player);
    // C_BaseEntity::GetAbsOrigin (the viewmodel hook resolves it); HeldObject::kAbsOrigin is
    // the server entity's field and read zeros on the client player.
    if (Hooks::GetViewmodelAbsOrigin && player)
        state.playerOrigin = Hooks::GetViewmodelAbsOrigin(const_cast<void *>(player));
    float viewOffsetZ = 0.0f;
    if (viewOffsetField && ReadGameMemory(base + viewOffsetField, &viewOffsetZ, sizeof(viewOffsetZ)))
        state.viewOffsetZ = viewOffsetZ;
    const auto &layout = PortalPlayerLayout(clientBase);
    if (!layout.Valid())
        return;
    Vector up;
    if (ReadGameMemory(base + layout.localUp, &up, sizeof(up)))
        state.localUp = up;
    int stick = 0;
    if (ReadGameMemory(base + layout.stickCamera, &stick, sizeof(stick)))
        state.stickCamera = stick;
}

static void WatchPortalPlayer(const void *player)
{
    if (player != s_PortalWatchPlayer) {
        s_PortalWatch.Reset();
        s_PortalWatchPlayer = player;
    }
}

static std::string FormatAngles(const QAngle &angles)
{
    return PortalDiagnostics::Format(Vector(angles.x, angles.y, angles.z));
}

static void LogPortalCrossing(const void *player, const void *portal, const QAngle &viewBefore,
                              const QAngle &viewAfter, const PortalDiagnostics::Snapshot &before,
                              const PortalDiagnostics::Snapshot &after)
{
    WatchPortalPlayer(player);
    const int crossing = s_PortalWatch.OnCrossing(std::chrono::steady_clock::now());
    if (crossing > 40)
        return;
    using PortalDiagnostics::Format;
    char head[96];
    std::snprintf(head, sizeof(head), "Portal diag: crossing %d through portal %p: ", crossing, portal);
    std::string line = std::string(head) + "engine view angles " + FormatAngles(viewBefore) + " -> " +
        FormatAngles(viewAfter) + "; player origin " + Format(before.playerOrigin) + " -> " +
        Format(after.playerOrigin);
    if (before.localUp && after.localUp)
        line += "; local up " + Format(*before.localUp, 3) + " -> " + Format(*after.localUp, 3);
    if (before.stickCamera && after.stickCamera)
        line += "; stick camera " + std::to_string(*before.stickCamera) + " -> " +
            std::to_string(*after.stickCamera);
    if (const auto rotation = ReadPortalRotation(portal))
        line += "; portal turns up into " + Format(rotation->Rotate({0, 0, 1}), 3);
    Logger::Write(line);
}

static void ObservePortalState(const void *player, PortalDiagnostics::Snapshot state,
                               std::uintptr_t clientBase, std::uint32_t viewOffsetField)
{
    if (!player)
        return;
    WatchPortalPlayer(player);
    ReadPlayerPortalState(player, state, clientBase, viewOffsetField);
    const auto now = std::chrono::steady_clock::now();
    char head[96];
    switch (s_PortalWatch.Next(now, PortalDiagnostics::Anomalous(state))) {
    case PortalDiagnostics::Watch::Line::Window:
        std::snprintf(head, sizeof(head), "Portal diag: %.2f s after crossing %d: ",
                      s_PortalWatch.WindowSeconds(now), s_PortalWatch.Crossings());
        break;
    case PortalDiagnostics::Watch::Line::Anomaly:
        std::snprintf(head, sizeof(head), "Portal diag: still off after %.1f s: ",
                      s_PortalWatch.AnomalySeconds(now));
        break;
    case PortalDiagnostics::Watch::Line::Cleared:
        std::snprintf(head, sizeof(head), "Portal diag: back to normal: ");
        break;
    default:
        return;
    }
    Logger::Write(head + PortalDiagnostics::Describe(state));
}

struct SourceHudTextureIdentity
{
    std::array<char, 64> shortName{};
    std::array<char, 64> textureFile{};
};

// Verified against CHudTexture::DrawSelf in the installed 32-bit client.dll.
// All sampled fields are checked against the actual material before use.
struct SourceHudTextureAtlas
{
    std::uint8_t renderUsingFont;
    std::uint8_t precached;
    char characterInFont;
    std::uint8_t padding;
    std::uint32_t font;
    int textureId;
    std::array<float, 4> uv;
    int left, right, top, bottom;
};
static_assert(sizeof(SourceHudTextureIdentity) == 128);
static_assert(sizeof(SourceHudTextureAtlas) == 44);

static std::optional<SourceHudTextureAtlas> ReadSourceHudTextureAtlas(const void *texture)
{
    if (!texture)
        return std::nullopt;
    constexpr std::size_t offset = sizeof(void *) + sizeof(SourceHudTextureIdentity);
    const auto base = reinterpret_cast<std::uintptr_t>(texture);
    if (base > UINTPTR_MAX - offset - sizeof(SourceHudTextureAtlas))
        return std::nullopt;
    SourceHudTextureAtlas atlas{};
    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(base + offset),
            &atlas, sizeof(atlas), &bytesRead) || bytesRead != sizeof(atlas) ||
        atlas.renderUsingFont != 0 || atlas.textureId < 0)
        return std::nullopt;
    return atlas;
}

static std::optional<SourceHudTextureIdentity> ReadSourceHudTextureIdentity(const void *texture)
{
    if (!texture)
        return std::nullopt;
    // Valve's x86 CHudTexture starts with a virtual-destructor vptr, followed
    // by these two 64-byte names. Read defensively: Portal 2's exact ABI is
    // not guaranteed to match SDK 2013.
    const auto base = reinterpret_cast<std::uintptr_t>(texture);
    if (base > UINTPTR_MAX - sizeof(void *))
        return std::nullopt;
    SourceHudTextureIdentity identity;
    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(GetCurrentProcess(),
            reinterpret_cast<const void *>(base + sizeof(void *)),
            &identity, sizeof(identity), &bytesRead) || bytesRead != sizeof(identity) ||
        !std::memchr(identity.shortName.data(), '\0', identity.shortName.size()) ||
        !std::memchr(identity.textureFile.data(), '\0', identity.textureFile.size()))
        return std::nullopt;
    const auto printable = [](const auto &name) {
        if (name[0] == '\0')
            return false;
        for (const char *at = name.data(); *at; ++at)
            if (*at < 32 || *at > 126)
                return false;
        return true;
    };
    if (!printable(identity.shortName) || !printable(identity.textureFile))
        return std::nullopt;
    return identity;
}

static std::string DescribeHudTexture(const SourceHudTextureIdentity &identity)
{
    const auto printable = [](const auto &name) {
        for (const char *at = name.data(); *at; ++at)
            if (*at < 32 || *at > 126)
                return false;
        return true;
    };
    return std::string("name=") +
        (printable(identity.shortName) ? identity.shortName.data() : "<unreadable>") +
        " material=" +
        (printable(identity.textureFile) ? identity.textureFile.data() : "<unreadable>");
}

struct NativeReticleSurface
{
    using ClipSetter = void(__cdecl *)(int, int, int, int);
    ClipSetter setter = nullptr;
    NativeReticle::ClipRect previous{};
    std::array<int, 2> translation{};

    void SetClipRect(const NativeReticle::ClipRect &rect)
    {
        setter(rect.left, rect.top, rect.right, rect.bottom);
    }
};

static std::optional<NativeReticleSurface> PrepareNativeReticleSurface(ISurface *surface)
{
    const auto read = [](std::uintptr_t address, void *output, std::size_t size) {
        SIZE_T bytesRead = 0;
        return address && ReadProcessMemory(GetCurrentProcess(),
            reinterpret_cast<const void *>(address), output, size, &bytesRead) && bytesRead == size;
    };
    std::uintptr_t table = 0;
    if (!read(reinterpret_cast<std::uintptr_t>(surface), &table, sizeof(table)))
        return std::nullopt;
    static thread_local std::uintptr_t checkedTable = 0;
    static thread_local std::uintptr_t checkedModule = 0;
    static thread_local const NativeReticle::SurfaceBuild *checkedBuild = nullptr;
    if (table != checkedTable) {
        checkedTable = table;
        checkedModule = 0;
        checkedBuild = nullptr;
        const auto module = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"vguimatsurface.dll"));
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS32 nt{};
        if (!read(module, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
            dos.e_lfanew <= 0 || dos.e_lfanew > 4096 ||
            !read(module + dos.e_lfanew, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
            return std::nullopt;
        const auto *known = NativeReticle::FindSurfaceBuild(nt.FileHeader.TimeDateStamp,
            nt.OptionalHeader.SizeOfImage);
        NativeReticle::SurfaceProbe probe{module, nt.FileHeader.TimeDateStamp,
            nt.OptionalHeader.SizeOfImage, table, 0, 0};
        // Read slots only from the recognized table, not an arbitrary vptr.
        if (!known || table != module + known->vtable ||
            !read(table + NativeReticle::kDrawTexturedSubRectSlot * sizeof(void *),
                &probe.drawTexturedSubRect, sizeof(probe.drawTexturedSubRect)) ||
            !read(table + NativeReticle::kGetScreenSizeSlot * sizeof(void *),
                &probe.getScreenSize, sizeof(probe.getScreenSize)) || NativeReticle::Match(probe) != known)
            return std::nullopt;
        constexpr std::array<std::uint8_t, 12> clipPrefix{
            0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x8B, 0x4D, 0x14, 0x8B, 0x55, 0x10};
        std::array<std::uint8_t, clipPrefix.size()> actual{};
        std::array<std::uint8_t, 6> rectCompare{};
        std::uint32_t comparedRect = 0;
        if (!read(module + known->clipSetter, actual.data(), actual.size()) || actual != clipPrefix ||
            !read(module + known->clipSetter + NativeReticle::kClipSetterRectCompare,
                rectCompare.data(), rectCompare.size()) ||
            rectCompare[0] != 0x39 || rectCompare[1] != 0x05)
            return std::nullopt;
        std::memcpy(&comparedRect, rectCompare.data() + 2, sizeof(comparedRect));
        if (comparedRect != module + known->clipRect)
            return std::nullopt;
        checkedModule = module;
        checkedBuild = known;
    }
    if (!checkedModule || !checkedBuild)
        return std::nullopt;
    NativeReticleSurface result;
    if (!read(checkedModule + checkedBuild->clipRect, &result.previous, sizeof(result.previous)) ||
        !read(reinterpret_cast<std::uintptr_t>(surface) + NativeReticle::kSurfaceTranslationOffset,
            result.translation.data(), sizeof(result.translation)))
        return std::nullopt;
    result.setter = reinterpret_cast<NativeReticleSurface::ClipSetter>(
        checkedModule + checkedBuild->clipSetter);
    return result;
}

static Portal2MaterialAbi::Kind CheckRenderContextAbi(IMatRenderContext *context)
{
    if (!context)
        return Portal2MaterialAbi::Kind::Unsupported;
    const auto read = [](const void *address, void *output, std::size_t size) {
        SIZE_T bytesRead = 0;
        return ReadProcessMemory(GetCurrentProcess(), address, output, size, &bytesRead) &&
            bytesRead == size;
    };
    std::uintptr_t vtable = 0;
    if (!read(context, &vtable, sizeof(vtable)) || !vtable)
        return Portal2MaterialAbi::Kind::Unsupported;
    static thread_local std::uintptr_t checkedVtable = 0;
    static thread_local Portal2MaterialAbi::Kind checkedKind = Portal2MaterialAbi::Kind::Unsupported;
    if (vtable == checkedVtable)
        return checkedKind;
    checkedVtable = vtable;
    checkedKind = Portal2MaterialAbi::Kind::Unsupported;

    const auto module = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"materialsystem.dll"));
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 nt{};
    if (!module || !read(reinterpret_cast<const void *>(module), &dos, sizeof(dos)) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 || dos.e_lfanew > 4096 ||
        !read(reinterpret_cast<const void *>(module + dos.e_lfanew), &nt, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        module > UINTPTR_MAX - nt.OptionalHeader.SizeOfImage)
        return checkedKind;
    const auto *build = Portal2MaterialAbi::FindBuild(nt.FileHeader.TimeDateStamp,
        nt.OptionalHeader.SizeOfImage);
    if (!build || !Portal2MaterialAbi::KnownVtable(*build, module, vtable))
        return checkedKind;
    Portal2MaterialAbi::Probe probe{module, nt.FileHeader.TimeDateStamp,
        nt.OptionalHeader.SizeOfImage, vtable, 0, 0, 0};
    const auto slot = [&](std::size_t index, std::uintptr_t &address) {
        return read(reinterpret_cast<const void *>(vtable + index * sizeof(std::uintptr_t)),
                    &address, sizeof(address));
    };
    if (slot(Portal2MaterialAbi::kViewportSlot, probe.viewport) &&
        slot(Portal2MaterialAbi::kGetViewportSlot, probe.getViewport) &&
        slot(Portal2MaterialAbi::kDrawScreenSpaceRectangleSlot, probe.drawScreenSpaceRectangle))
        checkedKind = Portal2MaterialAbi::Classify(probe);
    return checkedKind;
}

enum class ReticleMaterialDrawResult
{
    Drawn,
    AtlasUnavailable,
    MaterialUnavailable,
    EyeTargetUnavailable,
    ViewportUnavailable,
    ColorUnavailable,
    AbiUnsupported
};

static const char *ReticleDrawFailureName(ReticleMaterialDrawResult result)
{
    switch (result) {
    case ReticleMaterialDrawResult::AbiUnsupported:
        return "materialsystem.dll build or render-context ABI mismatch";
    case ReticleMaterialDrawResult::ViewportUnavailable:
        return "invalid viewport";
    case ReticleMaterialDrawResult::EyeTargetUnavailable:
        return "eye render target unavailable";
    case ReticleMaterialDrawResult::MaterialUnavailable:
        return "Source material unavailable";
    case ReticleMaterialDrawResult::ColorUnavailable:
        return "Source color unreadable";
    case ReticleMaterialDrawResult::AtlasUnavailable:
        return "Source atlas unavailable";
    default:
        return "unexpected draw result";
    }
}

static ReticleMaterialDrawResult DrawSourceReticleInEye(
    Game *game, const SourceHudTextureIdentity &identity,
    const SourceHudTextureAtlas &atlas, ITexture *eyeTarget,
    const AimFeedback::ScreenPoint &position, int width, int height,
    int eyeWidth, int eyeHeight, const void *sourceColor, int *sourceAlpha)
{
    if (!eyeTarget)
        return ReticleMaterialDrawResult::EyeTargetUnavailable;
    IMatRenderContext *context = game->m_MaterialSystem->GetRenderContext();
    if (!context)
        return ReticleMaterialDrawResult::EyeTargetUnavailable;
    if (CheckRenderContextAbi(context) == Portal2MaterialAbi::Kind::Unsupported) {
        context->Release();
        return ReticleMaterialDrawResult::AbiUnsupported;
    }
    if (context->GetRenderTarget() != eyeTarget) {
        context->Release();
        return ReticleMaterialDrawResult::EyeTargetUnavailable;
    }
    IMaterial *material = game->m_MaterialSystem->FindMaterial(
        identity.textureFile.data(), "VGUI textures", false);
    if (!material || material->IsErrorMaterial()) {
        context->Release();
        return ReticleMaterialDrawResult::MaterialUnavailable;
    }
    const int atlasWidth = material->GetMappingWidth();
    const int atlasHeight = material->GetMappingHeight();
    const auto source = AimFeedback::SourceHudAtlasRect(atlas.uv,
        atlas.left, atlas.right, atlas.top, atlas.bottom,
        atlasWidth, atlasHeight, width, height);
    if (!source) {
        context->Release();
        return ReticleMaterialDrawResult::AtlasUnavailable;
    }
    std::array<std::uint8_t, 4> color{255, 255, 255, 255};
    SIZE_T bytesRead = 0;
    if (!sourceColor || !ReadProcessMemory(GetCurrentProcess(), sourceColor,
            color.data(), color.size(), &bytesRead) || bytesRead != color.size()) {
        context->Release();
        return ReticleMaterialDrawResult::ColorUnavailable;
    }
    if (sourceAlpha)
        *sourceAlpha = color[3];
    int oldX = 0, oldY = 0, oldWidth = 0, oldHeight = 0;
    context->GetViewport(oldX, oldY, oldWidth, oldHeight);
    if (oldWidth <= 0 || oldHeight <= 0 || eyeWidth <= 0 || eyeHeight <= 0) {
        context->Release();
        return ReticleMaterialDrawResult::ViewportUnavailable;
    }
    const bool changeViewport = oldX != 0 || oldY != 0 ||
        oldWidth != eyeWidth || oldHeight != eyeHeight;
    if (changeViewport)
        context->Viewport(0, 0, eyeWidth, eyeHeight);
    float oldRed = 1.0f, oldGreen = 1.0f, oldBlue = 1.0f;
    material->GetColorModulation(&oldRed, &oldGreen, &oldBlue);
    const float oldAlpha = material->GetAlphaModulation();
    material->ColorModulate(color[0] / 255.0f, color[1] / 255.0f, color[2] / 255.0f);
    material->AlphaModulate(color[3] / 255.0f);
    context->DrawScreenSpaceRectangle(material, position.x, position.y,
        width, height, source->x0, source->y0, source->x1, source->y1,
        atlasWidth, atlasHeight);
    material->ColorModulate(oldRed, oldGreen, oldBlue);
    material->AlphaModulate(oldAlpha);
    if (changeViewport)
        context->Viewport(oldX, oldY, oldWidth, oldHeight);
    context->Release();
    return ReticleMaterialDrawResult::Drawn;
}

static std::string DescribeReticleEye(const char *name,
                                     const ReticleTelemetry::EyeCounts &counts)
{
    std::string result = std::string(name) + " drawn=" + std::to_string(counts.drawn) +
        " outside=" + std::to_string(counts.outside) +
        " failed=" + std::to_string(counts.failed);
    constexpr const char *iconNames[] = {"LI", "LV", "RI", "RV"};
    for (std::size_t index = 0; index < 4; ++index) {
        const auto &icon = counts.icons[index];
        result += " " + std::string(iconNames[index]) + "(a0/mid/255)=" +
            std::to_string(icon.zeroAlpha) + "/" +
            std::to_string(icon.partialAlpha) + "/" +
            std::to_string(icon.opaqueAlpha);
    }
    return result;
}

static void RecordReticleDraw(bool verbose, int eye, ReticleTelemetry::Icon icon,
                              int alpha, ReticleTelemetry::Result result)
{
    if (!verbose)
        return;
    static thread_local ReticleTelemetry telemetry;
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    const auto summary = telemetry.Record(eye == 1 ? ReticleTelemetry::Eye::Left :
        ReticleTelemetry::Eye::Right, icon, alpha, result,
        static_cast<std::uint64_t>(milliseconds));
    if (summary)
        Logger::Write("Stereo reticle 1s: " + DescribeReticleEye("L", summary->eyes[0]) +
            "; " + DescribeReticleEye("R", summary->eyes[1]));
}

Hooks::Hooks(Game *game)
{
	m_Game = game;
	m_VR = game->m_VR;
	m_PushedHud = true;
	m_HudCaptureRoute = HudCapture::RouteState{};
}

void Hooks::Initialize()
{
	if (MH_Initialize() != MH_OK)
	{
		Game::errorMsg("Failed to init MinHook");
		return;
	}
	m_MinHookInitialized = true;

	if (initSourceHooks() != 0)
		return;
	std::string failedHook;
	if (!m_RequiredHooks.CreateAll(failedHook)) {
		Logger::Write("Failed to create required hook " + failedHook);
		return;
	}
	if (!m_RequiredHooks.EnableAll(failedHook)) {
		Logger::Write("Failed to enable required hook " + failedHook);
		return;
	}
	m_CompatibilityHooks.Install([](const std::string &warning) { Logger::Write(warning); });
	m_VR->m_NativeRumbleHookActive = hkRumbleEffect.isEnabled;
	Logger::Write(std::string("In-game VR options paint hook: ") +
		(hkPaintTraverseEx.isEnabled ? "OK" : "MISSING (Options > VR hidden; VR/config.txt still applies)"));
	Logger::Write(std::string("Haptic hooks: RumbleEffect=") + (hkRumbleEffect.isEnabled ? "OK" : "MISSING") +
		" PropButtonPress=" + (hkPropButtonPress.isEnabled ? "OK" : "MISSING") +
		" FloorButtonPress=" + (hkFloorButtonPress.isEnabled ? "OK" : "MISSING") +
		" FloorButtonUnpress=" + (hkFloorButtonUnpress.isEnabled ? "OK" : "MISSING"));
	const bool useAimReady = hkServerPollForUse.isEnabled && hkClientPollForUse.isEnabled && hkEyePosition.isEnabled;
	Logger::Write(std::string("Controller-aimed use: server=") + (hkServerPollForUse.isEnabled ? "OK" : "MISSING") +
		" client=" + (hkClientPollForUse.isEnabled ? "OK" : "MISSING") +
		" eyePosition=" + (hkEyePosition.isEnabled ? "OK" : "MISSING") +
		" hover=" + (m_Game->m_Offsets->ServerFindUseEntity.address ? "OK" : "MISSING") +
		" precision=" + (m_Game->m_Offsets->ServerTraceLine.address &&
			m_Game->m_Offsets->ServerCalcNearestPoint.address ? "OK" : "MISSING (the game's wide search stays)") +
		(useAimReady ? "" : " (use keeps following the head)"));
	if (m_VR->m_Config.experimentalHudOverlay &&
		m_VR->m_HUDHandle != vr::k_ulOverlayHandleInvalid) {
		const auto *offsets = m_Game->m_Offsets;
		Logger::Write("Experimental HUD symbols: PushRenderTarget=" +
			std::string(offsets->PushRenderTargetAndViewport.address ? "OK" : "MISSING") +
			" PopRenderTarget=" +
			std::string(offsets->PopRenderTargetAndViewport.address ? "OK" : "MISSING") +
			" VGui_Paint=" + std::string(offsets->VGui_Paint.address ? "OK" : "MISSING"));
		if (offsets->PushRenderTargetAndViewport.address &&
			offsets->PopRenderTargetAndViewport.address && offsets->VGui_Paint.address) {
			const bool created =
				!hkPushRenderTargetAndViewport.createHook(
					(LPVOID)offsets->PushRenderTargetAndViewport.address, &dPushRenderTargetAndViewport) &&
				!hkPopRenderTargetAndViewport.createHook(
					(LPVOID)offsets->PopRenderTargetAndViewport.address, &dPopRenderTargetAndViewport) &&
				!hkVgui_Paint.createHook((LPVOID)offsets->VGui_Paint.address, &dVGui_Paint);
			if (created) {
				const bool pushEnabled = !hkPushRenderTargetAndViewport.enableHook();
				const bool popEnabled = pushEnabled && !hkPopRenderTargetAndViewport.enableHook();
				const bool paintEnabled = popEnabled && !hkVgui_Paint.enableHook();
				m_HudCaptureHooksReady = pushEnabled && popEnabled && paintEnabled;
				if (!m_HudCaptureHooksReady) {
					if (popEnabled && hkPopRenderTargetAndViewport.disableHook()) m_OptionalRollbackFailed = true;
					if (pushEnabled && hkPushRenderTargetAndViewport.disableHook()) m_OptionalRollbackFailed = true;
				}
			}
		}
		Logger::Write(m_HudCaptureHooksReady ?
			"Experimental HUD VGUI capture hooks enabled" :
			"Experimental HUD capture unavailable; stereo rendering remains enabled");
	}
    else if (m_VR->m_Config.hudInEyeCentered) {
        // Legacy eye HUD needs only the paint detour. Caption target-stack
        // hooks remain a separate optional group with their existing policy.
        const auto paint = m_Game->m_Offsets->VGui_Paint.address;
        m_EyeHudHookReady = paint &&
            !hkVgui_Paint.createHook(reinterpret_cast<LPVOID>(paint), &dVGui_Paint) &&
            !hkVgui_Paint.enableHook();
        Logger::Write(m_EyeHudHookReady ?
            "Legacy eye HUD paint hook enabled (pixels unverified)" :
            "Legacy eye HUD paint hook unavailable; original layout retained");
    }
    InitViewmodelAlignment();
    InitMuzzleSampling();
    InitShadowDepthReuse();
    Logger::Write(StereoRandom::Install() ?
        "Stereo random: the right eye reuses the left eye's random draws (material noise matches in both eyes)" :
        "Stereo random unavailable; each eye draws its own material noise");
	if (m_OptionalRollbackFailed) {
		Logger::Write("Optional hook rollback failed; runtime publication stopped");
		return;
	}
	m_Ready = true;
}

void Hooks::InitViewmodelAlignment()
{
    if (!m_VR->m_Config.experimentalViewmodelAlignment)
        return;
    const auto *offsets = m_Game->m_Offsets;
    const struct Symbol { const char *name; const Offset *offset; } symbols[] = {
        {"DrawViewModels", &offsets->DrawViewModels},
        {"ViewmodelCalcView", &offsets->ViewmodelCalcView},
        {"FormatViewModelAttachment", &offsets->FormatViewModelAttachment},
        {"SetViewmodelLocalOrigin", &offsets->SetViewmodelLocalOrigin},
        {"SetViewmodelLocalAngles", &offsets->SetViewmodelLocalAngles},
        {"ViewmodelScreenAspect", &offsets->ViewmodelScreenAspect}
    };
    bool available = true;
    for (const auto &symbol : symbols) {
        Logger::Write(std::string(symbol.name) + " ........ " +
            (symbol.offset->address ? "OK" : "MISSING") + " [optional viewmodel alignment]");
        available = available && symbol.offset->address != 0;
    }
    if (available) {
        const bool created =
            !hkDrawViewModels.createHook((LPVOID)offsets->DrawViewModels.address, &dDrawViewModels) &&
            !hkViewmodelCalcView.createHook((LPVOID)offsets->ViewmodelCalcView.address, &dViewmodelCalcView) &&
            !hkFormatViewModelAttachment.createHook((LPVOID)offsets->FormatViewModelAttachment.address, &dFormatViewModelAttachment) &&
            !hkViewmodelScreenAspect.createHook((LPVOID)offsets->ViewmodelScreenAspect.address, &dViewmodelScreenAspect);
        if (created) {
            SetViewmodelLocalOrigin = reinterpret_cast<tSetViewmodelLocalOrigin>(offsets->SetViewmodelLocalOrigin.address);
            SetViewmodelLocalAngles = reinterpret_cast<tSetViewmodelLocalAngles>(offsets->SetViewmodelLocalAngles.address);
            m_ViewmodelAlignmentReady = !hkDrawViewModels.enableHook() &&
                !hkViewmodelCalcView.enableHook() && !hkFormatViewModelAttachment.enableHook() &&
                !hkViewmodelScreenAspect.enableHook();
        }
    }
    if (!m_ViewmodelAlignmentReady) {
		if (hkDrawViewModels.isEnabled && hkDrawViewModels.disableHook()) m_OptionalRollbackFailed = true;
		if (hkViewmodelCalcView.isEnabled && hkViewmodelCalcView.disableHook()) m_OptionalRollbackFailed = true;
		if (hkFormatViewModelAttachment.isEnabled && hkFormatViewModelAttachment.disableHook()) m_OptionalRollbackFailed = true;
		if (hkViewmodelScreenAspect.isEnabled && hkViewmodelScreenAspect.disableHook()) m_OptionalRollbackFailed = true;
        SetViewmodelLocalOrigin = nullptr;
        SetViewmodelLocalAngles = nullptr;
    }
    Logger::Write(m_ViewmodelAlignmentReady ?
        "Experimental viewmodel alignment enabled: controller-locked native model; VR aspect; no player-view FOV attachment warp (hardware unverified)" :
        "Experimental viewmodel alignment unavailable; entire optional group disabled, legacy viewmodel retained");
}

bool Hooks::CanAlignViewmodel()
{
    if (!Portal2VRRuntime::IsPublished(g_Game, m_Game))
        return false;
    return ViewmodelAlignment::Eligibility{
        true, m_VR->m_IsVREnabled && m_VR->m_Config.experimentalViewmodelAlignment,
        m_Game->m_Hooks->m_ViewmodelAlignmentReady, m_VR->m_TrackingOutputValid,
        m_VR->m_RightControllerPose.valid, m_Game->m_EngineClient->IsInGame(),
        m_Game->m_VguiSurface->IsCursorVisible()}.Allowed();
}

void Hooks::InitMuzzleSampling()
{
    if (!m_VR->m_Config.aimFromViewmodelMuzzle)
        return;
    const auto *offsets = m_Game->m_Offsets;
    const struct Symbol { const char *name; const Offset *offset; } symbols[] = {
        {"ViewmodelFormatAttachment", &offsets->ViewmodelFormatAttachment},
        {"LookupViewmodelAttachment", &offsets->LookupViewmodelAttachment},
        {"GetViewmodelOwner", &offsets->GetViewmodelOwner},
        {"GetViewmodelAbsOrigin", &offsets->GetViewmodelAbsOrigin},
        {"GetViewmodelAbsAngles", &offsets->GetViewmodelAbsAngles}
    };
    bool available = m_ViewmodelAlignmentReady;
    for (const auto &symbol : symbols) {
        Logger::Write(std::string(symbol.name) + " ........ " +
            (symbol.offset->address ? "OK" : "MISSING") + " [optional muzzle sampling]");
        available = available && symbol.offset->address != 0;
    }
    if (available && !hkViewmodelFormatAttachment.createHook(
            reinterpret_cast<LPVOID>(offsets->ViewmodelFormatAttachment.address),
            &dViewmodelFormatAttachment)) {
        LookupViewmodelAttachment = reinterpret_cast<tLookupViewmodelAttachment>(offsets->LookupViewmodelAttachment.address);
        GetViewmodelOwner = reinterpret_cast<tGetViewmodelOwner>(offsets->GetViewmodelOwner.address);
        GetViewmodelAbsOrigin = reinterpret_cast<tGetViewmodelAbsOrigin>(offsets->GetViewmodelAbsOrigin.address);
        GetViewmodelAbsAngles = reinterpret_cast<tGetViewmodelAbsAngles>(offsets->GetViewmodelAbsAngles.address);
        m_MuzzleSamplingReady = !hkViewmodelFormatAttachment.enableHook();
    }
    if (!m_MuzzleSamplingReady) {
        LookupViewmodelAttachment = nullptr;
        GetViewmodelOwner = nullptr;
        GetViewmodelAbsOrigin = nullptr;
        GetViewmodelAbsAngles = nullptr;
    }
    Logger::Write(m_MuzzleSamplingReady ?
        "Muzzle sampling enabled: passive native animated attachment; beam uses current model pose" :
        "Muzzle sampling unavailable: requested muzzle beam suppressed; existing model alignment unchanged");
    Logger::Write(std::string("Aim line: ") +
        (m_VR->m_Config.experimentalWorldAimMarker ? "on" : "off") +
        "; reticle: " + (m_VR->m_Config.experimentalStereoReticle ?
            "rollback stereo Source atlas" : "original per-eye Source DrawSelf"));
}

void __fastcall Hooks::dViewmodelFormatAttachment(void *ecx, void *, int index, matrix3x4_t &matrix)
{
    hkViewmodelFormatAttachment.fOriginal(ecx, index, matrix);
    if (!CanAlignViewmodel() || !m_Game->m_Hooks->m_MuzzleSamplingReady)
        return;
    const auto local = m_Game->GetClientEntity(m_Game->m_EngineClient->GetLocalPlayer());
    if (!local || GetViewmodelOwner(ecx) != local)
        return;
    // Native SetupBones_AttachmentHelper passes zero-based i here and stores
    // i+1 afterwards (client 0x5D55C). Lookup uses the renderable subobject;
    // unlike GetAttachment it does not force a recursive bone setup.
    const int muzzle = LookupViewmodelAttachment(static_cast<char *>(ecx) + 4, "muzzle");
    if (muzzle <= 0 || index != muzzle - 1)
        return;
    m_VR->CaptureViewmodelMuzzle({matrix[0][3], matrix[1][3], matrix[2][3]},
                                GetViewmodelAbsOrigin(ecx), GetViewmodelAbsAngles(ecx));
}

void Hooks::InitShadowDepthReuse()
{
    const auto *offsets = m_Game->m_Offsets;
    const auto compute = offsets->ComputeShadowDepthTextures.address;
    const auto unlock = offsets->UnlockAllShadowDepthTextures.address;
    Logger::Write(std::string("ComputeShadowDepthTextures ........ ") + (compute ? "OK" : "MISSING") +
        " [optional shadow map reuse]");
    Logger::Write(std::string("UnlockAllShadowDepthTextures ........ ") + (unlock ? "OK" : "MISSING") +
        " [optional shadow map reuse]");
    if (compute && unlock &&
        !hkComputeShadowDepthTextures.createHook(reinterpret_cast<LPVOID>(compute), &dComputeShadowDepthTextures) &&
        !hkUnlockAllShadowDepthTextures.createHook(reinterpret_cast<LPVOID>(unlock), &dUnlockAllShadowDepthTextures)) {
        const bool computeEnabled = !hkComputeShadowDepthTextures.enableHook();
        m_ShadowReuseReady = computeEnabled && !hkUnlockAllShadowDepthTextures.enableHook();
        if (!m_ShadowReuseReady && computeEnabled && hkComputeShadowDepthTextures.disableHook())
            m_OptionalRollbackFailed = true;
    }
    const auto mode = m_VR->m_Config.shadowMapReuse;
    Logger::Write(!m_ShadowReuseReady ?
        "Shadow map reuse unavailable; each eye renders its own shadow maps" :
        mode == ShadowDepthReuse::Mode::On ? "Shadow maps: rendered once per stereo frame for both eyes" :
        mode == ShadowDepthReuse::Mode::AB ? "Shadow maps: A/B test, per eye in ab=0 windows, once per frame in ab=1" :
        "Shadow maps: rendered per eye (ShadowMapReuse=Off)");
}

// Once, after the first stretch of stereo frames: how many of the right eye's random draws
// came back from the left eye, so the log shows the replay ran.
void Hooks::LogStereoRandom()
{
    static unsigned frames = 0;
    static bool logged = false;
    if (logged || ++frames < 600) return;
    logged = true;
    const auto counts = StereoRandom::TakeCounts();
    Logger::Write("Stereo random over " + std::to_string(frames) + " stereo frames: left eye drew " +
                  std::to_string(counts.recorded) + ", right eye reused " + std::to_string(counts.replayed) +
                  " and drew " + std::to_string(counts.fresh) + " of its own");
}

void Hooks::BeginShadowPair()
{
    m_ShadowMs = 0.0;
}

void Hooks::FinishShadowPair()
{
    // The right eye never reached compute or unlock: pop the left eye's push now.
    if (m_ShadowPair.Finish() && m_ShadowManager)
        hkUnlockAllShadowDepthTextures.fOriginal(m_ShadowManager);
    if (m_Game->m_Hooks->m_ShadowReuseReady)
        m_VR->PerfRecord(PerfStats::Metric::ShadowDepth, m_ShadowMs);
}

void __fastcall Hooks::dComputeShadowDepthTextures(void *ecx, void *, const CViewSetup &view)
{
    if (!RuntimePublished() || !m_VR) {
        hkComputeShadowDepthTextures.fOriginal(ecx, view);
        return;
    }
    using namespace ShadowDepthReuse;
    const int eye = m_ActiveAimEye;
    const View current{{view.origin.x, view.origin.y, view.origin.z}, {view.angles.x, view.angles.y, view.angles.z}};
    const float maxDistance = MaxSecondEyeDistance(m_VR->m_Ipd * m_VR->m_IpdScale * m_VR->m_VRScale);
    const bool sameViewpoint = eye == kSecondEye && SameViewpoint(m_ShadowFirstView, current, maxDistance);
    const bool wasOpen = m_ShadowPair.Open();
    const ComputeAction action = m_ShadowPair.Compute(eye, m_VR->ShadowReuseWanted(), sameViewpoint);
    if (NeedsClose(action) && m_ShadowManager)
        hkUnlockAllShadowDepthTextures.fOriginal(m_ShadowManager);
    if (action == ComputeAction::Skip) {
        m_VR->PerfNoteShadowReuse(true);
        static bool logged = false;
        if (!logged) {
            logged = true;
            Logger::Write("Shadow maps: the right eye drew with the left eye's (left eye culled from " +
                std::to_string(CullPullback(maxDistance, view.fov, view.m_flAspectRatio)) + " units back)");
        }
        return;
    }
    if (eye == kSecondEye && wasOpen) {
        m_VR->PerfNoteShadowReuse(false);
        static bool logged = false;
        if (!logged) {
            logged = true;
            Logger::Write("Shadow maps: the eyes looked from different places (a portal between them); "
                "that frame rendered them per eye");
        }
    }
    m_ShadowManager = ecx;
    if (eye == kFirstEye)
        m_ShadowFirstView = current;
    const auto start = std::chrono::steady_clock::now();
    if (action == ComputeAction::Widened || action == ComputeAction::CloseThenWidened) {
        CViewSetup cull = view;
        float forward[3];
        Forward(current.angles, forward);
        const float pullback = CullPullback(maxDistance, view.fov, view.m_flAspectRatio);
        cull.origin.x -= forward[0] * pullback;
        cull.origin.y -= forward[1] * pullback;
        cull.origin.z -= forward[2] * pullback;
        hkComputeShadowDepthTextures.fOriginal(ecx, cull);
    } else {
        hkComputeShadowDepthTextures.fOriginal(ecx, view);
    }
    m_ShadowMs += PerfStats::ElapsedMs(start);
}

void __fastcall Hooks::dUnlockAllShadowDepthTextures(void *ecx, void *)
{
    if (RuntimePublished() && m_ShadowPair.Unlock(m_ActiveAimEye) == ShadowDepthReuse::UnlockAction::Hold)
        return; // the right eye still draws with these maps; its unlock releases them
    hkUnlockAllShadowDepthTextures.fOriginal(ecx);
}

void __fastcall Hooks::dDrawViewModels(void *ecx, void *, const CViewSetup &view, bool draw)
{
    // Portal 2 replaces this view's aspect with the engine's width/height-based
    // aspect (or convar override) inside DrawViewModels, client RVA 0x1F216D.
    // That is not the symmetric VR projection aspect. Override this draw only.
    const float aspect = CanAlignViewmodel() && m_ActiveAimEyeView ? view.m_flAspectRatio : 0.0f;
    ViewmodelAlignment::ProjectionScope scope(m_ViewmodelDrawAspect, aspect);
    // A gun model with its own arms (Mel's) draws without them: they are posed for a flat camera
    // and swing around the controller. Only this draw; the same material may dress a player model.
    MaterialAbi::HideScope arms(RuntimePublished() && m_VR ? m_VR->GunArmsMaterial() : nullptr);
    hkDrawViewModels.fOriginal(ecx, view, draw);
}

float __fastcall Hooks::dViewmodelScreenAspect(void *ecx, void *, int width, int height)
{
    const float nativeAspect = hkViewmodelScreenAspect.fOriginal(ecx, width, height);
    if (!RuntimePublished()) return nativeAspect;
    static bool logged = false;
    if (!logged && std::isfinite(m_ViewmodelDrawAspect) && m_ViewmodelDrawAspect > 0.0f) {
        logged = true;
        Logger::Write("Experimental viewmodel projection: nativeAspect=" + std::to_string(nativeAspect) +
            " eyeAspect=" + std::to_string(m_ViewmodelDrawAspect) +
            " dimensions=" + std::to_string(width) + "x" + std::to_string(height));
    }
    return ViewmodelAlignment::AspectOr(m_ViewmodelDrawAspect, nativeAspect);
}

void __fastcall Hooks::dViewmodelCalcView(void *ecx, void *, void *owner,
                                        const Vector &origin, const QAngle &angles)
{
    hkViewmodelCalcView.fOriginal(ecx, owner, origin, angles);
    if (!m_ControllerViewmodelUpdate || !CanAlignViewmodel())
        return;
    // The native function adds viewmodel offsets, bob and lag after our player
    // hook. Retain its housekeeping, then use Source setters (which invalidate
    // transforms) instead of writing guessed entity fields.
    SetViewmodelLocalOrigin(ecx, origin);
    SetViewmodelLocalAngles(ecx, angles);
    static bool logged = false;
    if (!logged) {
        logged = true;
        Logger::Write("Experimental viewmodel: native local pose set after bob/offset calculation; model pivot still requires VR calibration");
    }
}

void __cdecl Hooks::dFormatViewModelAttachment(void *owner, Vector &origin, bool inverse)
{
    if (CanAlignViewmodel()) {
        const auto local = m_Game->GetClientEntity(m_Game->m_EngineClient->GetLocalPlayer());
        // With identical model/world projection the forward and inverse FOV
        // conversions are identities. The native helper uses the cached player
        // view, so it cannot be used for either conversion in this mode.
        if (local && (!owner || owner == local))
            return;
    }
    hkFormatViewModelAttachment.fOriginal(owner, origin, inverse);
}

Hooks::~Hooks()
{
	if (m_MinHookInitialized) {
		if (MH_DisableHook(MH_ALL_HOOKS) != MH_OK)
			Logger::Write("Failed to disable all MinHook detours during teardown");
		if (MH_Uninitialize() != MH_OK)
			Logger::Write("Failed to uninitialize MinHook");
	}
}

bool Hooks::RollbackFailedInitialization()
{
	if (!m_MinHookInitialized) return true;
	const MH_STATUS disable = DisableUnpublishedHooks();
	// A callback may have entered its detour before the entries were disabled
	// and call fOriginal later. Uninitialize would free that trampoline. Keep
	// MinHook and the unpublished Game alive until process exit in dllmain.
	Logger::Write("MinHook startup rollback: disable=" + std::to_string(disable) +
		"; trampoline storage retained for in-flight callbacks");
	return disable == MH_OK;
}


int Hooks::initSourceHooks()
{
#define REQUIRE_HOOK(hook, target, detour) do { \
	LPVOID requiredTarget = (LPVOID)(target); \
	m_RequiredHooks.Add(#hook, [requiredTarget]() { return hook.createHook(requiredTarget, &detour); }, \
		[]() { return hook.enableHook(); }); \
} while (false)
#define REGISTER_IF_RESOLVED(hook, target, detour) do { \
	LPVOID resolvedTarget = (LPVOID)(target); \
	m_CompatibilityHooks.AddIfResolved(#hook, resolvedTarget, \
		[resolvedTarget]() { return hook.createHook(resolvedTarget, &detour); }, \
		[]() { return hook.enableHook(); }); \
} while (false)
	LPVOID pRenderViewVFunc = (LPVOID)(m_Game->m_Offsets->RenderView.address);
	REQUIRE_HOOK(hkRenderView, pRenderViewVFunc, dRenderView);

	LPVOID calcViewModelViewAddr = (LPVOID)(m_Game->m_Offsets->CalcViewModelView.address);
	REQUIRE_HOOK(hkCalcViewModelView, calcViewModelViewAddr, dCalcViewModelView);

	LPVOID ProcessUsercmdsAddr = (LPVOID)(m_Game->m_Offsets->ProcessUsercmds.address);
	REQUIRE_HOOK(hkProcessUsercmds, ProcessUsercmdsAddr, dProcessUsercmds);

	LPVOID ReadUserCmdAddr = (LPVOID)(m_Game->m_Offsets->ReadUserCmd.address);
	REQUIRE_HOOK(hkReadUsercmd, ReadUserCmdAddr, dReadUsercmd);

	LPVOID WriteUsercmdAddr = (LPVOID)(m_Game->m_Offsets->WriteUsercmd.address);
	REQUIRE_HOOK(hkWriteUsercmd, WriteUsercmdAddr, dWriteUsercmd);

	LPVOID EyePositionAddr = (LPVOID)(m_Game->m_Offsets->EyePosition.address);
	REGISTER_IF_RESOLVED(hkEyePosition, EyePositionAddr, dEyePosition);

	LPVOID Weapon_ShootPositionAddr = (LPVOID)(m_Game->m_Offsets->Weapon_ShootPosition.address);
	REGISTER_IF_RESOLVED(hkWeapon_ShootPosition, Weapon_ShootPositionAddr, dWeapon_ShootPosition);
	
	LPVOID TraceFirePortalAddr = (LPVOID)(m_Game->m_Offsets->TraceFirePortalServer.address);
	REQUIRE_HOOK(hkTraceFirePortal, TraceFirePortalAddr, dTraceFirePortal);

	REQUIRE_HOOK(hkCWeaponPortalgun_FirePortal, m_Game->m_Offsets->CWeaponPortalgun_FirePortal.address, dCWeaponPortalgun_FirePortal);

	LPVOID DrawSelfAddr = (LPVOID)(m_Game->m_Offsets->DrawSelf.address);
	REQUIRE_HOOK(hkDrawSelf, DrawSelfAddr, dDrawSelf);
	// Projection is called by our HUD hook, but does not need its own detour.
	ClipTransform = reinterpret_cast<tClipTransform>(m_Game->m_Offsets->ClipTransform.address);
	

	// Portalling
	LPVOID PlayerPortalledAddr = (LPVOID)(m_Game->m_Offsets->PlayerPortalled.address);
	REQUIRE_HOOK(hkPlayerPortalled, PlayerPortalledAddr, dPlayerPortalled);

	UTIL_Portal_FirstAlongRay = (tUTIL_Portal_FirstAlongRay)m_Game->m_Offsets->UTIL_Portal_FirstAlongRay.address;
	UTIL_IntersectRayWithPortal = (tUTIL_IntersectRayWithPortal)m_Game->m_Offsets->UTIL_IntersectRayWithPortal.address;
	UTIL_Portal_AngleTransform = (tUTIL_Portal_AngleTransform)m_Game->m_Offsets->UTIL_Portal_AngleTransform.address;

	LPVOID CreateMoveAddr = (LPVOID)(m_Game->m_Offsets->CreateMove.address);
	REQUIRE_HOOK(hkCreateMove, CreateMoveAddr, dCreateMove);

	// Grababbles
	REQUIRE_HOOK(hkUpdateObject, m_Game->m_Offsets->UpdateObject.address, dUpdateObject);
	REQUIRE_HOOK(hkUpdateObjectVM, m_Game->m_Offsets->UpdateObjectVM.address, dUpdateObjectVM);
	REQUIRE_HOOK(hkEyeAngles, m_Game->m_Offsets->EyeAngles.address, dEyeAngles);
	REGISTER_IF_RESOLVED(hkGetPreferredCarryAngles, m_Game->m_Offsets->m_HeldObjectLayout.preferredCarryAngles,
		dGetPreferredCarryAngles);
	// +use aimed with the gun. Without all three hooks +use keeps following the head.
	REGISTER_IF_RESOLVED(hkServerPollForUse, m_Game->m_Offsets->ServerPollForUse.address, dServerPollForUse);
	REGISTER_IF_RESOLVED(hkClientPollForUse, m_Game->m_Offsets->ClientPollForUse.address, dClientPollForUse);
	FindUseEntity = (tFindUseEntity)m_Game->m_Offsets->ServerFindUseEntity.address;
	ServerTraceLine = (tServerTraceLine)m_Game->m_Offsets->ServerTraceLine.address;
	CalcNearestPoint = (tCalcNearestPoint)m_Game->m_Offsets->ServerCalcNearestPoint.address;

	// Haptics: optional, each one only disables its own vibration source.
	REGISTER_IF_RESOLVED(hkRumbleEffect, m_Game->m_Offsets->RumbleEffect.address, dRumbleEffect);
	REGISTER_IF_RESOLVED(hkPropButtonPress, m_Game->m_Offsets->PropButtonPress.address, dPropButtonPress);
	REGISTER_IF_RESOLVED(hkFloorButtonPress, m_Game->m_Offsets->FloorButtonPress.address, dFloorButtonPress);
	REGISTER_IF_RESOLVED(hkFloorButtonUnpress, m_Game->m_Offsets->FloorButtonUnpress.address, dFloorButtonUnpress);

	// Options > VR paints above every menu panel; unresolved when the VGUI ABI is unverified.
	REGISTER_IF_RESOLVED(hkPaintTraverseEx, m_VR->m_OptionsMenu.PaintTarget(), dPaintTraverseEx);

	// Game instructor hints in the caption overlay; without them hints keep Source's layout.
	REGISTER_IF_RESOLVED(hkLocatorPaint, m_Game->m_Offsets->LocatorPanelPaint.address, dLocatorPaint);
	REGISTER_IF_RESOLVED(hkLocatorDrawTarget, m_Game->m_Offsets->LocatorDrawTarget.address, dLocatorDrawTarget);
	REGISTER_IF_RESOLVED(hkGetHudSize, m_Game->m_Offsets->LocatorHudSize.address, dGetHudSize);
	REGISTER_IF_RESOLVED(hkGetVectorInScreenSpace, m_Game->m_Offsets->GetVectorInScreenSpace.address,
		dGetVectorInScreenSpace);
	REGISTER_IF_RESOLVED(hkLocatorSetBinding, m_Game->m_Offsets->LocatorSetBinding.address, dLocatorSetBinding);
	REGISTER_IF_RESOLVED(hkLocatorUseBindingImage, m_Game->m_Offsets->LocatorUseBindingImage.address,
		dLocatorUseBindingImage);

	// Portal Gun VFX
	REQUIRE_HOOK(hkGetDefaultFOV, m_Game->m_Offsets->GetDefaultFOV.address, dGetDefaultFOV);
	REQUIRE_HOOK(hkGetFOV, m_Game->m_Offsets->GetFOV.address, dGetFOV);
	REGISTER_IF_RESOLVED(hkGetViewModelFOV, m_Game->m_Offsets->GetViewModelFOV.address, dGetViewModelFOV);
	
	// Particles and crosshair
	REQUIRE_HOOK(hkSetDrawOnlyForSplitScreenUser, m_Game->m_Offsets->SetDrawOnlyForSplitScreenUser.address, dSetDrawOnlyForSplitScreenUser);
	REQUIRE_HOOK(hkCHudCrosshair_ShouldDraw, m_Game->m_Offsets->CHudCrosshair_ShouldDraw.address, dCHudCrosshair_ShouldDraw);

	//
	EntityIndex = (tEntindex)m_Game->m_Offsets->CBaseEntity_entindex.address;
	GetOwner = (tGetOwner)m_Game->m_Offsets->GetOwner.address;
#undef REQUIRE_HOOK
#undef REGISTER_IF_RESOLVED
	return 0;
} 

bool __fastcall Hooks::dCHudCrosshair_ShouldDraw(void* ecx, void* edx) {
	bool shouldDraw = hkCHudCrosshair_ShouldDraw.fOriginal(ecx);
	if (Portal2VRRuntime::IsPublished(g_Game, m_Game) && m_VR->m_IsVREnabled &&
		m_Game->m_EngineClient->IsInGame() &&
		m_VR->m_RenderDiagnostics.First(shouldDraw ? RenderDiagnosticEvent::CrosshairShouldDrawTrue :
			RenderDiagnosticEvent::CrosshairShouldDrawFalse))
		Logger::Write(std::string("Crosshair ShouldDraw: Source returned ") +
			(shouldDraw ? "true" : "false") + " (actual pixels unverified)");

	return shouldDraw;
}

void __fastcall Hooks::dSetDrawOnlyForSplitScreenUser(void* ecx, void* edx, int nSlot) {
	hkSetDrawOnlyForSplitScreenUser.fOriginal(ecx, RuntimePublished() ? -1 : nSlot);
}

void __fastcall Hooks::dRenderView(void *ecx, void *edx, CViewSetup &setup, CViewSetup &hudViewSetup, int nClearFlags, int whatToDraw)
{
	// MinHook may dispatch this while Game::Initialize is still enabling hooks.
	if (!Portal2VRRuntime::IsPublished(g_Game, m_Game))
		return hkRenderView.fOriginal(ecx, setup, hudViewSetup, nClearFlags, whatToDraw);
	m_VR->ApplyPendingPortalOrientation(setup.origin);
    if (!m_VR->m_TrackingOutputValid) {
        if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::TrackingBypass))
            Logger::Write("RenderView: stereo bypassed because tracking output is invalid");
        return hkRenderView.fOriginal(ecx, setup, hudViewSetup, nClearFlags, whatToDraw);
	}
	if (!m_VR->m_CreatedVRTextures) {
		m_VR->CreateVRTextures();
	}
	if (!m_VR->m_CreatedVRTextures) {
        if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::RenderTargetBypass))
            Logger::Write("RenderView: stereo bypassed because VR render targets are unavailable");
        return hkRenderView.fOriginal(ecx, setup, hudViewSetup, nClearFlags, whatToDraw);
    }

	// With the in-world menu the paused world stays in both eyes, without the gun and the HUD.
	// The pause screen is looked up now, so the frame that pauses already goes this way.
	m_VR->m_OptionsMenu.ObservePauseScreen();
	const bool worldMenu = m_VR->WorldMenuWanted();
	const int eyeDraw = worldMenu ? whatToDraw & ~(RENDERVIEW_DRAWVIEWMODEL | RENDERVIEW_DRAWHUD) : whatToDraw;
	if (m_Game->m_VguiSurface->IsCursorVisible() && !worldMenu) {
        if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::CursorBypass))
            Logger::Write("RenderView: stereo bypassed while VGUI cursor is visible");
		return hkRenderView.fOriginal(ecx, setup, hudViewSetup, nClearFlags, whatToDraw);
	}

	//VPanel* g_pFullscreenRootPanel = *(VPanel**)(m_Game->m_Offsets->g_pFullscreenRootPanel.address);

	m_VR->SubmitFrameTiming();
	const auto stereoStart = std::chrono::steady_clock::now();
	IMaterialSystem* matSystem = m_Game->m_MaterialSystem;

	hudViewSetup.width = m_VR->m_RenderWidth;
	hudViewSetup.height = m_VR->m_RenderHeight;
	hudViewSetup.fov = m_VR->m_Fov;
	//hudViewSetup.fovViewmodel = m_VR->m_Fov;
	hudViewSetup.m_flAspectRatio = m_VR->m_Aspect;

	hudViewSetup.m_nUnscaledWidth = m_VR->m_RenderWidth;
	hudViewSetup.m_nUnscaledHeight = m_VR->m_RenderHeight;

	Vector position = setup.origin;
	const Vector engineEye = setup.origin;     // for the portal diagnostics
	const Vector engineAngles = setup.angles;

    if (!m_VR->ExperimentalPortalOrientation() && m_VR->m_ApplyPortalRotationOffset) {
		Vector vec = position - m_VR->m_SetupOrigin;
		float distance = sqrt(vec.x * vec.x + vec.y * vec.y + vec.z * vec.z);

		// Rudimentary portalling detection
		if (distance > 35) {
			//m_VR->m_RotationOffset.x += m_VR->m_PortalRotationOffset.x;
			m_VR->m_RotationOffset.y += m_VR->m_PortalRotationOffset.y;
			//m_VR->m_RotationOffset.z += m_VR->m_PortalRotationOffset.z;

			m_VR->UpdateHMDAngles();

			m_VR->m_ApplyPortalRotationOffset = false;
		}
	}

	{
		const GunAnchor::Vec3 eye{position.x, position.y, position.z};
		const Vector &last = m_VR->m_SetupOrigin;
		const float newTrail = m_GunAnchorPosed ? GunAnchor::Distance(
			{m_GunAnchorEye.x, m_GunAnchorEye.y, m_GunAnchorEye.z}, eye) : -1.0f;
		m_VR->PerfNoteGunAnchor(GunAnchor::Distance({last.x, last.y, last.z}, eye), newTrail);
		m_GunAnchorPosed = false;
	}
	m_VR->m_SetupOrigin = position;
	m_VR->UpdatePhysicalCrouchCamera();
	m_VR->UpdateRoomscaleRenderAnchor(position);
	m_VR->UpdateRenderAim();
	m_VR->PlaceTimeTablet();

	Vector hmdAngle = m_VR->GetViewAngle();
	QAngle inGameAngle(hmdAngle.x, hmdAngle.y, hmdAngle.z);
	m_Game->m_EngineClient->SetViewAngles(inGameAngle);

	float aspect = setup.m_flAspectRatio;

	setup.x = 0;
	setup.y = 0;
	setup.width = m_VR->m_RenderWidth;
	setup.height = m_VR->m_RenderHeight;
	setup.m_nUnscaledWidth = m_VR->m_RenderWidth;
	setup.m_nUnscaledHeight = m_VR->m_RenderHeight;
	setup.fov = m_VR->m_Fov;
	setup.fovViewmodel = m_VR->m_Fov;
	setup.m_flAspectRatio = m_VR->m_Aspect;
	setup.zNear = 6;
	setup.zNearViewmodel = 2;
	setup.angles = hmdAngle;

	CViewSetup leftEyeView = setup;
	CViewSetup rightEyeView = setup;

	int playerIndex = m_Game->m_EngineClient->GetLocalPlayer();
	C_BasePlayer* localPlayer = (C_BasePlayer*)m_Game->GetClientEntity(playerIndex);

	// Left eye CViewSetup
	QAngle tempAngle = QAngle(setup.angles.x, setup.angles.y, setup.angles.z);
	const Vector leftEyeWanted = m_VR->GetViewOriginLeft(position);
	leftEyeView.origin = m_VR->TraceEye((uint32_t*)localPlayer, position, leftEyeWanted, tempAngle);
	{
		PortalDiagnostics::Snapshot portalState;
		portalState.engineEye = engineEye;
		portalState.engineAngles = engineAngles;
		portalState.hmdAngles = hmdAngle;
		portalState.yawOffset = m_VR->m_RotationOffset.y;
		portalState.leftEye = leftEyeView.origin;
		portalState.leftEyeThroughPortal = PortalDiagnostics::Length(Vector(
			leftEyeView.origin.x - leftEyeWanted.x, leftEyeView.origin.y - leftEyeWanted.y,
			leftEyeView.origin.z - leftEyeWanted.z)) > 0.01f;
		ObservePortalState(localPlayer, portalState, m_Game->m_BaseClient,
			m_Game->m_Offsets->m_PlayerFields.viewOffsetZ);
	}
	if (m_VR->ExperimentalPortalOrientation())
		leftEyeView.angles = Vector(tempAngle.x, tempAngle.y, tempAngle.z);
	else
		leftEyeView.angles.y = tempAngle.y;

	//std::cout << "dRenderView - Left Start\n";
	IMatRenderContext* rndrContext = matSystem->GetRenderContext();
	rndrContext->SetRenderTarget(m_VR->m_LeftEyeTexture);
	rndrContext->Release();
	const CViewSetup *previousAimEyeView = m_ActiveAimEyeView;
	const int previousAimEye = m_ActiveAimEye;
	const float previousReticleScale = m_ActiveReticleScale;
	// One distance/size for the entire stereo pair and all portal-status layers.
	const float reticleScale = NativeReticle::DistanceScale(m_VR->m_Config.reticleDistanceScaling,
		VectorLength(m_VR->m_AimPos - (position + m_VR->GetHmdViewOffset())), m_VR->m_VRScale);
	m_ActiveAimEyeView = &leftEyeView;
	m_ActiveAimEye = 1;
	m_ActiveReticleScale = reticleScale;
	BeginShadowPair();
	auto eyeStart = std::chrono::steady_clock::now();
	StereoRandom::BeginEye(StereoRandomReplay::Eye::Left);
	hkRenderView.fOriginal(ecx, leftEyeView, hudViewSetup, nClearFlags, eyeDraw);
	StereoRandom::EndEye();
	m_VR->PerfRecord(PerfStats::Metric::RenderLeft, PerfStats::ElapsedMs(eyeStart));
	m_ActiveAimEyeView = previousAimEyeView;
	m_ActiveAimEye = previousAimEye;
	m_ActiveReticleScale = previousReticleScale;
	
	// Right eye CViewSetup
	tempAngle = QAngle(setup.angles.x, setup.angles.y, setup.angles.z);
	rightEyeView.origin = m_VR->TraceEye((uint32_t*)localPlayer, position, m_VR->GetViewOriginRight(position), tempAngle);
	if (m_VR->ExperimentalPortalOrientation())
		rightEyeView.angles = Vector(tempAngle.x, tempAngle.y, tempAngle.z);
	else
		rightEyeView.angles.y = tempAngle.y;

	//std::cout << "dRenderView - Right Start\n";
	rndrContext = matSystem->GetRenderContext();
	rndrContext->SetRenderTarget(m_VR->m_RightEyeTexture);
	rndrContext->Release();
	m_ActiveAimEyeView = &rightEyeView;
	m_ActiveAimEye = 2;
	m_ActiveReticleScale = reticleScale;
	eyeStart = std::chrono::steady_clock::now();
	StereoRandom::BeginEye(StereoRandomReplay::Eye::Right);
	hkRenderView.fOriginal(ecx, rightEyeView, hudViewSetup, nClearFlags, eyeDraw);
	StereoRandom::EndEye();
	m_VR->PerfRecord(PerfStats::Metric::RenderRight, PerfStats::ElapsedMs(eyeStart));
	FinishShadowPair();
	LogStereoRandom();
	m_ActiveAimEyeView = previousAimEyeView;
	m_ActiveAimEye = previousAimEye;
	m_ActiveReticleScale = previousReticleScale;


	if (m_VR->ZoomViewWanted()) {
		// Binocular zoom: a narrow view from between the eyes, without the gun
		// or the HUD. It is not an aim eye, so the reticle hooks leave it alone.
		CViewSetup zoomView = setup;
		tempAngle = QAngle(setup.angles.x, setup.angles.y, setup.angles.z);
		zoomView.origin = m_VR->TraceEye((uint32_t*)localPlayer, position, m_VR->GetViewOrigin(position), tempAngle);
		if (m_VR->ExperimentalPortalOrientation())
			zoomView.angles = Vector(tempAngle.x, tempAngle.y, tempAngle.z);
		else
			zoomView.angles.y = tempAngle.y;
		zoomView.width = zoomView.m_nUnscaledWidth = BinocularZoom::kTextureWidth;
		zoomView.height = zoomView.m_nUnscaledHeight = BinocularZoom::kTextureHeight;
		zoomView.fov = zoomView.fovViewmodel = m_VR->ZoomFovDegrees();
		zoomView.m_flAspectRatio = static_cast<float>(BinocularZoom::kTextureWidth) / BinocularZoom::kTextureHeight;

		rndrContext = matSystem->GetRenderContext();
		rndrContext->SetRenderTarget(m_VR->m_ZoomTexture);
		rndrContext->Release();
		eyeStart = std::chrono::steady_clock::now();
		hkRenderView.fOriginal(ecx, zoomView, hudViewSetup, nClearFlags,
			whatToDraw & ~(RENDERVIEW_DRAWVIEWMODEL | RENDERVIEW_DRAWHUD));
		m_VR->NoteZoomRendered(PerfStats::ElapsedMs(eyeStart));
	}

	m_PushedHud = false;



	rndrContext = matSystem->GetRenderContext();
	rndrContext->SetRenderTarget(NULL);
	rndrContext->Release();

	/*rndrContext = matSystem->GetRenderContext();

	ITexture* fullscreenTxt = rndrContext->GetRenderTarget();

	Rect_t srcRect;
	srcRect.x = setup.x;
	srcRect.y = setup.y;
	srcRect.width = 1920;
	srcRect.height = 1080;

	rndrContext->SetRenderTarget(m_VR->m_RightEyeTexture);
	rndrContext->CopyRenderTargetToTextureEx(fullscreenTxt, 0, &srcRect, &srcRect);

	rndrContext->SetRenderTarget(NULL);
	rndrContext->Release();*/

	if (m_VR->m_RenderWindow && !worldMenu) {
		setup.m_flAspectRatio = aspect;

		//setup.width, setup.height
		eyeStart = std::chrono::steady_clock::now();
		hkRenderView.fOriginal(ecx, setup, hudViewSetup, nClearFlags, whatToDraw);
		m_VR->PerfRecord(PerfStats::Metric::RenderWindow, PerfStats::ElapsedMs(eyeStart));
	}


	m_VR->PerfRecord(PerfStats::Metric::RenderStereo, PerfStats::ElapsedMs(stereoStart));
	m_VR->m_RenderedNewFrame = true;
    if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::StereoRendered))
        Logger::Write("RenderView: first stereo pair rendered");
}

bool __fastcall Hooks::dCreateMove(void *ecx, void *edx, float flInputSampleTime, CUserCmd *cmd)
{
	if (!RuntimePublished()) return hkCreateMove.fOriginal(ecx, flInputSampleTime, cmd);
	if (!cmd->command_number)
		return hkCreateMove.fOriginal(ecx, flInputSampleTime, cmd);
	const int manualButtons = cmd->buttons & (IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT | IN_JUMP);

	if (m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid)
	{
		cmd->viewangles = m_VR->m_HmdAngAbs;
		if (m_VR->m_PhysicalCrouch.Ducking())
			cmd->buttons |= IN_DUCK;

		vr::InputAnalogActionData_t analogActionData;
		if (m_VR->GetAnalogActionData(m_VR->WalkAction(), analogActionData)) {
			const auto movement = TrackingSpace::RebaseAnalogToView(
				analogActionData.x, analogActionData.y, m_VR->GetMovementForward(), m_VR->m_HmdForward);
			cmd->forwardmove += movement.forward * MAX_LINEAR_SPEED;
			cmd->sidemove += movement.side * MAX_LINEAR_SPEED;

			// We'll only be moving fwd or sideways
			cmd->upmove = 0.0f;

			SetMovementButtons(cmd);
		}

	}
	m_VR->ObserveRoomscaleCommand(cmd->command_number); // diagnostic only; never changes CUserCmd
	const bool manualMovement = RoomscaleMotion::HasManualInput(
		cmd->forwardmove, cmd->sidemove, cmd->upmove, manualButtons != 0);
	if (const auto movement = m_VR->GetRoomscaleCommand(cmd->command_number, manualMovement)) {
		cmd->forwardmove += movement->forward;
		cmd->sidemove += movement->side;
		SetMovementButtons(cmd);
	}

	return false;
}

void __fastcall Hooks::dCalcViewModelView(void *ecx, void *edx, const Vector &eyePosition, const QAngle &eyeAngles)
{
	if (!RuntimePublished()) return hkCalcViewModelView.fOriginal(ecx, eyePosition, eyeAngles);
	Vector vecNewOrigin = eyePosition;
	QAngle vecNewAngles = eyeAngles;

	//std::cout << "dCalcViewModelView: (" << m_VR->m_IsVREnabled << ")\n";

	const bool localPlayer = ecx == m_Game->GetClientEntity(m_Game->m_EngineClient->GetLocalPlayer());
	if (m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid && m_VR->m_RightControllerPose.valid)
	{
		// This frame's eye: m_SetupOrigin still holds the last frame's until RenderView, which
		// left the gun behind the camera while moving (issue #9, gun_anchor.h).
		vecNewOrigin = m_VR->GetRecommendedViewmodelAbsPos(eyePosition);
		vecNewAngles = m_VR->GetRecommendedViewmodelAbsAngle();
		if (localPlayer) {
			m_GunAnchorEye = eyePosition;
			m_GunAnchorPosed = true;
		}
	}


    const bool previousControllerUpdate = m_ControllerViewmodelUpdate;
    m_ControllerViewmodelUpdate = CanAlignViewmodel() && localPlayer;
    hkCalcViewModelView.fOriginal(ecx, vecNewOrigin, vecNewAngles);
    m_ControllerViewmodelUpdate = previousControllerUpdate;
}

float __fastcall Hooks::dProcessUsercmds(void *ecx, void *edx, edict_t *player, void *buf, int numcmds, int totalcmds, int dropped_packets, bool ignore, bool paused)
{
	if (!RuntimePublished())
		return hkProcessUsercmds.fOriginal(ecx, player, buf, numcmds, totalcmds, dropped_packets, ignore, paused);
	Server_BaseEntity *pPlayer = (Server_BaseEntity*)player->m_pUnk->GetBaseEntity();

	int index = EntityIndex(pPlayer);
	const int priorIndex = m_Game->m_CurrentUsercmdID;
	m_Game->m_CurrentUsercmdID = index;

	const auto result = hkProcessUsercmds.fOriginal(ecx, player, buf, numcmds, totalcmds, dropped_packets, ignore, paused);
	m_Game->m_CurrentUsercmdID = priorIndex;
	return result;
}

int Hooks::dWriteUsercmd(bf_write *buf, CUserCmd *to, CUserCmd *from)
{
	auto result =  hkWriteUsercmd.fOriginal(buf, to, from);
	if (!RuntimePublished()) return result;

	// Let's write our stuff into the buffer
	if (m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid && m_VR->m_RightControllerPose.valid)
	{
		Vector controllerPos = m_VR->GetRightControllerAbsPos();
		QAngle controllerAngles = m_VR->GetRightControllerAbsAngle();

		buf->WriteChar(-2);
		buf->WriteBitVec3Coord(controllerPos);
		buf->WriteBitAngles(controllerAngles);
	}

	return result;
}

int Hooks::dReadUsercmd(bf_read *buf, CUserCmd* move, CUserCmd* from)
{
	auto result = hkReadUsercmd.fOriginal(buf, move, from);
	if (!RuntimePublished()) return result;

	int i = m_Game->m_CurrentUsercmdID;
	if (!ValidPlayerSlot(m_Game, i)) return result;
	auto& vrPlayer = m_Game->m_PlayersVRInfo[i];

	auto pos = buf->Tell();
	int res = buf->ReadChar();

	// This means we got a VR player on the other side
	if (res == -2)
	{
		vrPlayer.isUsingVR = true;
		buf->ReadBitVec3Coord(vrPlayer.controllerPos);
		buf->ReadBitAngles(vrPlayer.controllerAngle);
	}
	else {
		vrPlayer.isUsingVR = false;
		buf->Seek(pos);
	}

	return result;
}


Vector *Hooks::dEyePosition(void *ecx, void *edx, Vector *eyePos)
{
	Vector *result = hkEyePosition.fOriginal(ecx, eyePos);
	// Only inside dServerPollForUse, and only for the player it runs for.
	if (!result || !m_UseAimPlayer || ecx != m_UseAimPlayer)
		return result;
	if (m_UseInGamePoll)
		m_UseGameSearched = true;
	switch (UseAimFor(ecx)) {
	case UseAim::Local:
		*result = m_VR->GetRightControllerAbsPos();
		break;
	case UseAim::Remote:
		*result = m_Game->m_PlayersVRInfo[EntityIndex(ecx)].controllerPos;
		break;
	case UseAim::Head:
		break;
	}
	return result;
}

// FindUseEntity tries a straight trace first. When that hits nothing usable it sweeps ten
// 32-unit hull traces from 45 degrees below to 45 degrees above the aim (72 units long), then
// takes anything usable within 100 units whose nearest point lies in a 53 degree cone
// (sv_player_use_cone_size 0.6). That suits a head looking at its target; from the gun it
// reaches things far off the line. A pick stands only if the gun's ray hits it, or ends
// within this many degrees of it.
static constexpr float kUseAimToleranceDegrees = 8.0f;

// Call only while dServerPollForUse has the gun answering for this player's eyes.
static bool GunRayReaches(void *player, void *entity)
{
	if (!Hooks::ServerTraceLine || !Hooks::CalcNearestPoint || !player || !entity)
		return true;
	Vector eye;
	if (!Hooks::dEyePosition(player, nullptr, &eye))
		return true;
	Vector forward, right, up;
	QAngle::AngleVectors(Hooks::dEyeAngles(player, nullptr), &forward, &right, &up);
	const Vector end = eye + forward * 1024.0f;
	// trace_t: endpos at +0x0C, m_pEnt at +0x4C (as FindUseEntity reads them).
	alignas(16) unsigned char trace[256]{};
	Hooks::ServerTraceLine(eye, end, 0x600400B, player, 0, trace);
	if (*reinterpret_cast<void **>(trace + 0x4C) == entity)
		return true;
	const Vector rayEnd = *reinterpret_cast<const Vector *>(trace + 0x0C);
	Vector nearest;
	Hooks::CalcNearestPoint(static_cast<unsigned char *>(entity) + 0xE8, rayEnd, &nearest);
	Vector toward = nearest - eye;
	const float pickDistance = VectorNormalize(toward);
	if (pickDistance < 0.01f)
		return true;
	if (UseTarget::HiddenBehindHit(VectorLength(rayEnd - eye), pickDistance))
		return false;
	return DotProduct(toward, forward) >= std::cos(kUseAimToleranceDegrees * 3.14159265f / 180.0f);
}

// CBaseEntity::ObjectCaps on a server entity (see UseTarget::kObjectCapsSlot).
static int ServerObjectCaps(void *entity)
{
	using ObjectCaps = int(__thiscall *)(void *);
	return (*reinterpret_cast<ObjectCaps **>(entity))[UseTarget::kObjectCapsSlot](entity);
}

// Server CBaseEntity::m_nRenderMode and m_fEffects, looked up once in server.dll's datamap.
struct ServerRenderFields
{
	std::uint32_t renderMode = 0;
	std::uint32_t effects = 0;
	bool Valid() const { return renderMode && effects; }
};

static const ServerRenderFields &RenderFields(std::uintptr_t serverBase)
{
	static const ServerRenderFields fields = [serverBase] {
		const ServerRenderFields found{
			ModuleDatamap::Field(serverBase, "m_nRenderMode", UseTarget::kFieldCharacter, 0x400),
			ModuleDatamap::Field(serverBase, "m_fEffects", PortalDiagnostics::kFieldInteger, 0x400)};
		char text[160];
		if (found.Valid())
			std::snprintf(text, sizeof(text), "Use skips models nobody can see (render mode at +0x%X, effects at +0x%X)",
				found.renderMode, found.effects);
		else
			std::snprintf(text, sizeof(text), "Use render fields not found in server.dll's datamap: invisible models stay usable");
		Logger::Write(text);
		return found;
	}();
	return fields;
}

// A server entity drawn as nothing, other than a brush (see UseTarget::UnseenModel).
static bool UnseenModelEntity(const void *entity, std::uintptr_t serverBase)
{
	const auto &fields = RenderFields(serverBase);
	if (!entity || !fields.Valid())
		return false;
	const auto *base = static_cast<const unsigned char *>(entity);
	std::uint8_t renderMode = 0;
	int effects = 0;
	const char *model = nullptr;
	char first = 0;
	if (!ReadGameMemory(base + fields.renderMode, &renderMode, sizeof(renderMode)) ||
		!ReadGameMemory(base + fields.effects, &effects, sizeof(effects)))
		return false;
	if (ReadGameMemory(base + HeldObject::kModelName, &model, sizeof(model)) && model)
		ReadGameMemory(model, &first, sizeof(first));
	if (!UseTarget::UnseenModel(renderMode, effects, first == '*', nullptr))
		return false;
	char className[32]{};
	const char *name = nullptr;
	if (ReadGameMemory(base + HeldObject::kClassName, &name, sizeof(name)) && name)
		for (std::size_t i = 0; i + 1 < sizeof(className); ++i)
			if (!ReadGameMemory(name + i, &className[i], 1) || !className[i])
				break;
	return UseTarget::UnseenModel(renderMode, effects, first == '*', className);
}

// The server entity's class name, or empty when it cannot be read.
static void ServerClassName(const void *entity, char (&className)[32])
{
	className[0] = 0;
	const char *name = nullptr;
	if (!entity || !ReadGameMemory(static_cast<const unsigned char *>(entity) + HeldObject::kClassName, &name, sizeof(name)) || !name)
		return;
	for (std::size_t i = 0; i + 1 < sizeof(className); ++i) {
		if (!ReadGameMemory(name + i, &className[i], 1)) {
			className[i] = 0;
			return;
		}
		if (!className[i])
			return;
	}
	className[sizeof(className) - 1] = 0;
}

// When the gun's line stops on a small body nothing can use, and a func_button within reach rests
// on its top (Reloaded's pedestals, see UseTarget::ButtonBodyCandidate), that button.
// Call only while dServerPollForUse has the gun answering for this player's eyes.
static void *ButtonOnAimedBody(void *player)
{
	if (!Hooks::ServerTraceLine || !Hooks::CalcNearestPoint || !player)
		return nullptr;
	Vector eye;
	if (!Hooks::dEyePosition(player, nullptr, &eye))
		return nullptr;
	Vector forward, right, up;
	QAngle::AngleVectors(Hooks::dEyeAngles(player, nullptr), &forward, &right, &up);
	// trace_t: endpos at +0x0C, startsolid at +0x37, m_pEnt at +0x4C.
	alignas(16) unsigned char line[256]{};
	Hooks::ServerTraceLine(eye, eye + forward * 1024.0f, 0x600400B, player, 0, line);
	void *const body = *reinterpret_cast<void **>(line + 0x4C);
	if (!body || line[0x37] || UseTarget::PressUsable(ServerObjectCaps(body)))
		return nullptr;
	const Vector hit = *reinterpret_cast<const Vector *>(line + 0x0C);
	// The body's extent along each world axis: its nearest points to places far off each side.
	unsigned char *const collision = static_cast<unsigned char *>(body) + 0xE8;
	float mins[3], maxs[3];
	for (int axis = 0; axis < 3; ++axis) {
		for (const float side : {1.0e5f, -1.0e5f}) {
			Vector away = hit, nearest;
			(axis == 0 ? away.x : axis == 1 ? away.y : away.z) += side;
			Hooks::CalcNearestPoint(collision, away, &nearest);
			const float value = axis == 0 ? nearest.x : axis == 1 ? nearest.y : nearest.z;
			(side > 0.0f ? maxs : mins)[axis] = value;
		}
	}
	if (!UseTarget::ButtonBodyCandidate(mins, maxs, VectorLength(hit - eye)))
		return nullptr;
	float start[3], end[3];
	UseTarget::ButtonProbe(mins, maxs, start, end);
	// The probe ignores the body, so a button sunk into the pedestal's box is still found.
	alignas(16) unsigned char probe[256]{};
	Hooks::ServerTraceLine(Vector(start[0], start[1], start[2]), Vector(end[0], end[1], end[2]), 0x600400B, body, 0, probe);
	void *const button = *reinterpret_cast<void **>(probe + 0x4C);
	if (!button || button == body || probe[0x37] || !UseTarget::PressUsable(ServerObjectCaps(button)))
		return nullptr;
	char className[32];
	ServerClassName(button, className);
	if (!UseTarget::ButtonOnBody(className))
		return nullptr;
	Vector nearest;
	Hooks::CalcNearestPoint(static_cast<unsigned char *>(button) + 0xE8, eye, &nearest);
	const float distance = VectorLength(nearest - eye);
	const bool reached = UseTarget::ButtonWithinReach(distance);

	// Each button once as taken and once as out of reach, so a headset test shows both.
	static void *loggedTaken = nullptr;
	static void *loggedFar = nullptr;
	static int logLines = 0;
	void *&logged = reached ? loggedTaken : loggedFar;
	if (button != logged && logLines < 40) {
		logged = button;
		++logLines;
		char bodyClass[32];
		ServerClassName(body, bodyClass);
		char text[220];
		std::snprintf(text, sizeof(text), "Use %s the func_button on the %s the gun points at (%.0f units from the gun, reach %.0f; body %.0fx%.0fx%.0f)",
			reached ? "takes" : "cannot reach", bodyClass[0] ? bodyClass : "entity", distance, UseTarget::kButtonUseReach,
			maxs[0] - mins[0], maxs[1] - mins[1], maxs[2] - mins[2]);
		Logger::Write(text);
	}
	return reached ? button : nullptr;
}

// The gun's straight ray with the server's collision, for the gunless ring: the client never
// gets some of it (Mel's tram floor). One trace a tick, just long enough for the ring's reach.
// Call only while dServerPollForUse has the gun answering for this player's eyes.
static void NoteServerAim(void *player)
{
	constexpr float kLength = 128.0f;
	if (!Hooks::ServerTraceLine || !player)
		return;
	Vector eye;
	if (!Hooks::dEyePosition(player, nullptr, &eye))
		return;
	Vector forward, right, up;
	QAngle::AngleVectors(Hooks::dEyeAngles(player, nullptr), &forward, &right, &up);
	// trace_t: plane.normal at +0x18, fraction at +0x2C, startsolid at +0x37.
	alignas(16) unsigned char trace[256]{};
	Hooks::ServerTraceLine(eye, eye + forward * kLength, 0x600400B, player, 0, trace);
	const float fraction = *reinterpret_cast<const float *>(trace + 0x2C);
	const Vector normal = *reinterpret_cast<const Vector *>(trace + 0x18);
	const bool startSolid = trace[0x37] != 0;
	Hooks::m_VR->NoteServerAim(forward, fraction * kLength, normal,
		std::isfinite(fraction) && fraction < 1.0f && !startSolid);
}

// The search for the +use target reads EyePosition and EyeVectors, which answers through
// EyeAngles. In this scope both answer with the gun, so use acts on what the gun points at.
void __fastcall Hooks::dServerPollForUse(void* ecx, void* edx, bool basicUse, void** useEntity, void** usePortal)
{
	if (!RuntimePublished() || !hkClientPollForUse.isEnabled || !hkEyePosition.isEnabled ||
		UseAimFor(ecx) == UseAim::Head)
		return hkServerPollForUse.fOriginal(ecx, basicUse, useEntity, usePortal);
	const bool wasOverriding = m_VR->m_OverrideEyeAngles;
	void *const previousPlayer = m_UseAimPlayer;
	m_VR->m_OverrideEyeAngles = true;
	m_UseAimPlayer = ecx;
	// The game's search reads EyePosition; the checks before it (the window after a press) do not.
	const bool wasInGamePoll = m_UseInGamePoll;
	m_UseInGamePoll = true;
	m_UseGameSearched = false;
	hkServerPollForUse.fOriginal(ecx, basicUse, useEntity, usePortal);
	const bool gameSearched = m_UseGameSearched;
	m_UseInGamePoll = wasInGamePoll;
	// A button on the pedestal the gun points at is the target, though the game's search cannot
	// see it past the pedestal's rim from a hand held below the cap. A held object stays first:
	// a press drops it. It is handed over only where the game itself searched after a press
	// (see UseTarget::PedestalPickFor): every pick returned here is pressed at once.
	const bool local = IsLocalPlayerEntity(ecx);
	void *const pedestalButton = local && m_VR->m_HoldTracker.Holding() ? nullptr : ButtonOnAimedBody(ecx);
	static std::array<UseTarget::SearchRun, 24> searchRuns{};
	const int playerIndex = EntityIndex ? EntityIndex(ecx) : 0;
	if (useEntity && playerIndex > 0 && playerIndex < static_cast<int>(searchRuns.size())) {
		switch (UseTarget::PedestalPickFor(searchRuns[playerIndex], basicUse, gameSearched, *useEntity != nullptr,
			pedestalButton != nullptr)) {
		case UseTarget::PedestalPick::Take: {
			*useEntity = pedestalButton;
			if (usePortal)
				*usePortal = nullptr;
			static int logLines = 0;
			if (logLines < 40) {
				++logLines;
				Logger::Write(std::string("Use presses the func_button on the pedestal the gun points at (") +
					(basicUse ? "in the tick of the press" : "later in the press's search window") + ")");
			}
			break;
		}
		case UseTarget::PedestalPick::Drop:
			*useEntity = nullptr;
			if (usePortal)
				*usePortal = nullptr;
			break;
		case UseTarget::PedestalPick::Keep:
			break;
		}
	}
	const std::uintptr_t serverBase = m_Game->m_BaseServer;
	if (useEntity && *useEntity && UnseenModelEntity(*useEntity, serverBase)) {
		if (local)
			m_VR->NoteUnseenUseTarget(*useEntity);
		*useEntity = nullptr;
	}
	// Picks through a portal keep the game's own search; the straight ray cannot judge them.
	if (useEntity && *useEntity && *useEntity != pedestalButton && !(usePortal && *usePortal) &&
		!GunRayReaches(ecx, *useEntity)) {
		*useEntity = nullptr;
		if (local)
			m_VR->NoteControllerUseDropped();
	}
	if (FindUseEntity && local) {
		// What a press would act on right now: the aim line and the gun hand show it.
		void *portal = nullptr;
		void *hover = useEntity && *useEntity ? *useEntity : pedestalButton ? pedestalButton : FindUseEntity(ecx, &portal);
		if (hover && UnseenModelEntity(hover, serverBase)) {
			m_VR->NoteUnseenUseTarget(hover);
			hover = nullptr;
		}
		if (hover && hover != pedestalButton && !portal && !GunRayReaches(ecx, hover))
			hover = nullptr;
		if (hover) {
			const int caps = ServerObjectCaps(hover);
			if (!UseTarget::PressUsable(caps)) {
				static bool logged = false;
				if (!logged) {
					logged = true;
					Logger::Write("Use hover ignores a target a press cannot use (ObjectCaps " +
						std::to_string(caps) + ", a train's directional use)");
				}
				hover = nullptr;
			}
		}
		m_VR->NoteUseHover(hover);
		NoteServerAim(ecx);
	}
	m_UseAimPlayer = previousPlayer;
	if (!wasOverriding)
		m_VR->m_OverrideEyeAngles = false;
	if (useEntity && *useEntity && IsLocalPlayerEntity(ecx))
		m_VR->NoteControllerUse();
}

// The client names its own pick in the usercmd, made from the head, and the server searches
// by itself only when the command names none. Naming none hands the choice to the server.
void __fastcall Hooks::dClientPollForUse(void* ecx, void* edx, bool basicUse, void** useEntity, void** usePortal)
{
	if (RuntimePublished() && hkServerPollForUse.isEnabled && hkEyePosition.isEnabled &&
		m_VR->ControllerUseWanted() &&
		ecx == m_Game->GetClientEntity(m_Game->m_EngineClient->GetLocalPlayer()))
		return;
	hkClientPollForUse.fOriginal(ecx, basicUse, useEntity, usePortal);
}

void Hooks::dPushRenderTargetAndViewport(void *ecx, void *edx, ITexture *pTexture, ITexture *pDepthTexture, int nViewX, int nViewY, int nViewW, int nViewH)
{
	if (!RuntimePublished())
		return hkPushRenderTargetAndViewport.fOriginal(ecx, pTexture, pDepthTexture, nViewX, nViewY, nViewW, nViewH);
	const bool inPaint = m_VguiPaintActive;
	const bool published = Portal2VRRuntime::IsPublished(g_Game, m_Game);
	const bool redirect = published && m_HudCaptureRoute.AllowsRedirect() &&
		HudCapture::ShouldRedirectTarget(m_VR->m_Config.experimentalHudOverlay,
			m_Game->m_Hooks->m_HudCaptureHooksReady, m_VR->m_CreatedVRTextures,
			inPaint, m_Game->m_VguiSurface->IsCursorVisible(), m_PushedHud) &&
		m_VR->m_HUDTexture && m_VR->m_VKHUD.m_VRTexture.handle;
	if (inPaint) {
		++m_HudPushDepth;
		m_HudPushSeenDuringPaint = true;
	}
	if (published && m_VR->m_Config.experimentalHudOverlay &&
		m_Game->m_EngineClient->IsInGame()) {
		const auto event = inPaint ? RenderDiagnosticEvent::HudPushInPaint :
			RenderDiagnosticEvent::HudPushOutsidePaint;
		if (m_VR->m_RenderDiagnostics.First(event))
			Logger::Write(std::string("Experimental HUD render-target push: inEligiblePaint=") +
				std::to_string(inPaint) + " redirect=" + std::to_string(redirect) +
				" alreadyRedirected=" + std::to_string(m_PushedHud) +
				" hudTargetReady=" + std::to_string(m_VR->m_HUDTexture != nullptr &&
					m_VR->m_VKHUD.m_VRTexture.handle != nullptr) +
				" sourceTarget=" + std::to_string(pTexture != nullptr) +
				" viewport=" + std::to_string(nViewW) + "x" + std::to_string(nViewH));
	}
	if (redirect)
	{
		m_HudRedirectSeenDuringPaint = true;
		if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::HudRedirected))
			Logger::Write("Experimental HUD render-target redirect reached (painted pixels unverified)");
		pTexture = m_VR->m_HUDTexture;
		hkPushRenderTargetAndViewport.fOriginal(ecx, pTexture, pDepthTexture, nViewX, nViewY, nViewW, nViewH);
		IMatRenderContext *renderContext = m_Game->m_MaterialSystem->GetRenderContext();
		renderContext->OverrideAlphaWriteEnable(true, true);
		renderContext->ClearColor4ub(0, 0, 0, 0);
		renderContext->ClearBuffers(true, false);
		renderContext->Release();

		m_VR->m_RenderedHud = true;
		m_PushedHud = true;
		m_HudTargetActive = true;
	}
	else
	{
		hkPushRenderTargetAndViewport.fOriginal(ecx, pTexture, pDepthTexture, nViewX, nViewY, nViewW, nViewH);
	}
}

void Hooks::dPopRenderTargetAndViewport(void *ecx, void *edx)
{
	if (!RuntimePublished()) return hkPopRenderTargetAndViewport.fOriginal(ecx);
	if (m_VguiPaintActive && !HudCapture::ShouldForwardPaintPop(
		m_ExplicitHudCaptureActive, m_HudPushDepth)) {
		m_HudUnexpectedPopDuringPaint = true;
		return;
	}
	if (m_VguiPaintActive && m_HudPushDepth > 0)
		--m_HudPushDepth;
	if (m_HudTargetActive && m_HudPushDepth == 0)
	{
		IMatRenderContext* renderContext = m_Game->m_MaterialSystem->GetRenderContext();
		renderContext->OverrideAlphaWriteEnable(false, false);
		renderContext->ClearColor4ub(0, 0, 0, 255);
		renderContext->Release();
		m_HudTargetActive = false;
	}

	hkPopRenderTargetAndViewport.fOriginal(ecx);
}

void Hooks::dVGui_Paint(void *ecx, void *edx, int mode)
{
    if (RuntimePublished() && m_Game->m_Hooks->m_EyeHudHookReady &&
        m_VR->m_Config.hudInEyeCentered && !m_VR->m_Config.experimentalHudOverlay &&
        m_VR->m_AimMode != 2 && EyeHud::IsGameplayOnlyPaint(mode, PAINT_INGAMEPANELS) && m_ActiveAimEyeView &&
        m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid && m_VR->m_CreatedVRTextures &&
        m_Game->m_EngineClient->IsInGame() && !m_Game->m_VguiSurface->IsCursorVisible()) {
        const auto release = [](IMatRenderContext *context) { if (context) context->Release(); };
        std::unique_ptr<IMatRenderContext, decltype(release)> context(
            m_Game->m_MaterialSystem->GetRenderContext(), release);
        if (context && CheckRenderContextAbi(context.get()) != Portal2MaterialAbi::Kind::Unsupported) {
            ITexture *eyeTarget = m_ActiveAimEye == 1 ? m_VR->m_LeftEyeTexture :
                m_ActiveAimEye == 2 ? m_VR->m_RightEyeTexture : nullptr;
            const EyeHud::GameplayScope scope{true, true, true, true, true, false,
                true, eyeTarget && context->GetRenderTarget() == eyeTarget, true};
            if (EyeHud::CanCenter(scope, m_VR->m_Config.hudInEyeCentered,
                    m_VR->m_Config.experimentalHudOverlay, m_VR->m_AimMode)) {
                int windowWidth = 0, windowHeight = 0;
                context->GetWindowSize(windowWidth, windowHeight);
                const auto &eye = *m_ActiveAimEyeView;
                const auto rect = EyeHud::CenteredRect(eye.width, eye.height, windowWidth, windowHeight,
                    m_VR->m_Config.hudInEyeScale, m_VR->m_Config.hudInEyeVerticalOffset);
                EyeHud::Rect previous{};
                context->GetViewport(previous.x, previous.y, previous.width, previous.height);
                if (rect && previous.width > 0 && previous.height > 0) {
                    // VGUI initializes its orthographic canvas from this viewport.
                    // Never rebind the eye target or alter its depth attachment.
                    EyeHud::ViewportScope<IMatRenderContext> viewport(*context, previous, *rect);
                    return hkVgui_Paint.fOriginal(ecx, mode);
                }
            }
        }
    }
	if (!Portal2VRRuntime::IsPublished(g_Game, m_Game) ||
		!m_VR->m_Config.experimentalHudOverlay)
		return hkVgui_Paint.fOriginal(ecx, mode);

	const bool inGame = m_Game->m_EngineClient->IsInGame();
	const bool cursorVisible = m_Game->m_VguiSurface->IsCursorVisible();
	const bool targetReady = m_VR->m_HUDTexture && m_VR->m_VKHUD.m_VRTexture.handle;
	const bool capture = HudCapture::CanCapturePaint(true, m_Game->m_Hooks->m_HudCaptureHooksReady,
		m_VR->m_CreatedVRTextures, targetReady, m_VR->m_RenderedNewFrame,
		inGame, cursorVisible);
	auto logPaintState = [&](const char *phase) {
		Logger::Write(std::string("Experimental HUD VGui_Paint ") + phase +
			": mode=" + std::to_string(mode) + " inGame=" + std::to_string(inGame) +
			" cursor=" + std::to_string(cursorVisible) +
			" hooks=" + std::to_string(m_Game->m_Hooks->m_HudCaptureHooksReady) +
			" textures=" + std::to_string(m_VR->m_CreatedVRTextures) +
			" target=" + std::to_string(targetReady) +
			" stereoFrame=" + std::to_string(m_VR->m_RenderedNewFrame));
	};
	if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::HudPaintEntered))
		logPaintState("first call");
	if (inGame && m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::HudPaintInGame))
		logPaintState("first in-game call");
	if (!capture)
		return hkVgui_Paint.fOriginal(ecx, mode);
	if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::HudPaintEligible))
		logPaintState("first eligible call");
	const bool explicitCapture = m_HudCaptureRoute.ShouldCaptureExplicitly(
		capture, (mode & PAINT_UIPANELS) != 0, m_VR->m_RenderedHud);
	IMatRenderContext *captureContext = nullptr;
	if (explicitCapture) {
		captureContext = m_Game->m_MaterialSystem->GetRenderContext();
		if (!captureContext) {
			if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::HudExplicitContextUnavailable))
				Logger::Write("Experimental HUD: explicit capture skipped; render context unavailable");
			return hkVgui_Paint.fOriginal(ecx, mode | PAINT_UIPANELS | PAINT_INGAMEPANELS);
		}
	}

	m_HudPushSeenDuringPaint = false;
	m_HudRedirectSeenDuringPaint = false;
	m_HudUnexpectedPopDuringPaint = false;
	m_ExplicitHudCaptureActive = captureContext != nullptr;
	m_VguiPaintActive = true;
	if (captureContext) {
		// The observed post-stereo UI paint has no nested target push. Bracket
		// that paint using the already-resolved six-argument Source ABI.
		hkPushRenderTargetAndViewport.fOriginal(captureContext, m_VR->m_HUDTexture,
			nullptr, 0, 0, m_VR->m_RenderWidth, m_VR->m_RenderHeight);
		captureContext->OverrideAlphaWriteEnable(true, true);
		captureContext->ClearColor4ub(0, 0, 0, 0);
		captureContext->ClearBuffers(true, false);
	}
	mode |= PAINT_UIPANELS | PAINT_INGAMEPANELS;
	hkVgui_Paint.fOriginal(ecx, mode);
	if (captureContext) {
		const unsigned unmatchedNestedPushes = m_HudPushDepth;
		HudCapture::UnwindNestedTargets(m_HudPushDepth, [&] {
			hkPopRenderTargetAndViewport.fOriginal(captureContext);
		});
		captureContext->OverrideAlphaWriteEnable(false, false);
		captureContext->ClearColor4ub(0, 0, 0, 255);
		hkPopRenderTargetAndViewport.fOriginal(captureContext);
		m_ExplicitHudCaptureActive = false;
		captureContext->Release();
		if (m_HudCaptureRoute.ObserveExplicitPaint(
			m_HudPushSeenDuringPaint || m_HudUnexpectedPopDuringPaint)) {
			m_VR->m_RenderedHud = false;
			if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::HudExplicitUnexpectedPush))
				Logger::Write("Experimental HUD: unexpected target stack operation in explicit paint; capture disabled until restart (unmatched pushes unwound=" +
					std::to_string(unmatchedNestedPushes) + ", unmatched pop blocked=" +
					std::to_string(m_HudUnexpectedPopDuringPaint) + ")");
		} else {
			m_VR->m_RenderedHud = true;
			if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::HudExplicitCapture))
				Logger::Write("Experimental HUD: explicit UI paint captured to vrHUD (pixels/alpha unverified)");
		}
	}
	m_VguiPaintActive = false;
	if (!captureContext && !m_HudRedirectSeenDuringPaint &&
		m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::HudPaintNoRedirect))
		Logger::Write("Experimental HUD: eligible VGui_Paint returned without redirect; "
			"render-target push during paint=" + std::to_string(m_HudPushSeenDuringPaint));
	if (!captureContext && m_HudCaptureRoute.ObserveRedirectPaint(
		m_HudPushSeenDuringPaint, m_HudRedirectSeenDuringPaint))
		Logger::Write("Experimental HUD: no nested VGUI target push; explicit UI capture armed");
	if (m_HudPushDepth || m_HudTargetActive) {
		if (m_HudTargetActive) {
			IMatRenderContext* context = m_Game->m_MaterialSystem->GetRenderContext();
			context->OverrideAlphaWriteEnable(false, false);
			context->ClearColor4ub(0, 0, 0, 255);
			context->Release();
		}
		Logger::Write("Experimental HUD: VGUI render target stack was unbalanced; capture disabled until restart");
		m_Game->m_Hooks->m_HudCaptureHooksReady = false;
		m_HudPushDepth = 0;
		m_HudTargetActive = false;
		m_PushedHud = false;
		m_VR->m_RenderedHud = false;
	}
}

Vector* __fastcall Hooks::dWeapon_ShootPosition(void* ecx, void* edx, Vector* eyePos)
{
	// This address is also used by another virtual method. Only the audited
	// FirePortal call is allowed to replace its hidden Vector return value.
	const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
	Vector* result = hkWeapon_ShootPosition.fOriginal(ecx, eyePos);
	if (!RuntimePublished() || !result) return result;
	if (m_VR->m_HeldAnchorActive && CompatibilityHooks::IsVerifiedShootCaller(
		caller, m_Game->m_Offsets->m_HeldObjectLayout.holdShootCaller)) {
		*result = m_VR->m_HeldAnchorStart;
		return result;
	}
	if (!CompatibilityHooks::IsVerifiedShootCaller(
		caller, m_Game->m_Offsets->Weapon_ShootPosition.shootCaller)) return result;

	int localIndex = m_Game->m_EngineClient->GetLocalPlayer();
	int index = EntityIndex(ecx);
	if (!ValidPlayerSlot(m_Game, index)) return result;

	auto vrPlayer = m_Game->m_PlayersVRInfo[index];

	if (m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid && m_VR->m_RightControllerPose.valid && localIndex == index) {
		*result = m_VR->GetRightControllerAbsPos();	
	}
	else if (vrPlayer.isUsingVR)
	{
		*result = vrPlayer.controllerPos;
	}

	return result;
}

void* Hooks::dCWeaponPortalgun_FirePortal(void* ecx, void* edx, bool bPortal2, Vector* pVector) {
	if (!RuntimePublished()) return hkCWeaponPortalgun_FirePortal.fOriginal(ecx, bPortal2, pVector);
	bool wasTrue = m_VR->m_OverrideEyeAngles;
	const int localIndex = m_Game->m_EngineClient ?
		m_Game->m_EngineClient->GetLocalPlayer() : -1;
	void *owner = GetOwner(ecx);
	const bool localShot = Haptics::IsLocalShot(localIndex, owner ? EntityIndex(owner) : -1);

	m_VR->m_OverrideEyeAngles = true;

	auto result = hkCWeaponPortalgun_FirePortal.fOriginal(ecx, bPortal2, pVector);
	// This is a candidate fire event, not proof of successful portal placement.
	// Queue on the local weapon owner only; VR API calls stay on the update thread.
	if (localShot)
		m_VR->QueuePortalShotHaptic();

	if (!wasTrue)
		m_VR->m_OverrideEyeAngles = false;

	return result;
}

bool __fastcall Hooks::dTraceFirePortal(void* ecx, void* edx, const Vector& vTraceStart, const Vector& vDirection, bool bPortal2, int iPlacedBy, void* tr) //trace_tx& tr, Vector& vFinalPosition //  , Vector& vFinalPosition, QAngle& qFinalAngles, int iPlacedBy, bool bTest /*= false*/
{
	if (!RuntimePublished())
		return hkTraceFirePortal.fOriginal(ecx, vTraceStart, vDirection, bPortal2, iPlacedBy, tr);
	Vector vNewTraceStart = vTraceStart;
	Vector vNewDirection = vDirection;

	if (iPlacedBy == 2) {
		int localIndex = m_Game->m_EngineClient->GetLocalPlayer();

		auto owner = GetOwner(ecx);

		if (owner) {
			int index = EntityIndex(owner);
			if (!ValidPlayerSlot(m_Game, index))
				return hkTraceFirePortal.fOriginal(ecx, vTraceStart, vDirection, bPortal2, iPlacedBy, tr);

			auto vrPlayer = m_Game->m_PlayersVRInfo[index];

			if (m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid && m_VR->m_RightControllerPose.valid && localIndex == index) {
				vNewTraceStart = m_VR->GetRightControllerAbsPos();
				vNewDirection = m_VR->m_RightControllerForward;
			}
			else if (vrPlayer.isUsingVR)
			{
				vNewTraceStart = vrPlayer.controllerPos;
				Vector fwd, rt, up;
				QAngle::AngleVectors(vrPlayer.controllerAngle, &fwd, &rt, &up);
				vNewDirection = fwd;
			}
		}
	}

	return hkTraceFirePortal.fOriginal(ecx, vNewTraceStart, vNewDirection, bPortal2, iPlacedBy, tr);
}

void __fastcall Hooks::dPlayerPortalled(void* ecx, void* edx, void* a2, __int64 a3)
{
	if (!RuntimePublished()) return hkPlayerPortalled.fOriginal(ecx, a2, a3);
	CBaseEntity* pBaseEntity = (CBaseEntity*)ecx;
	const int playerIndex = m_Game->m_EngineClient->GetLocalPlayer();
	const bool localPlayer = playerIndex > 0 &&
		m_Game->GetClientEntity(playerIndex) == pBaseEntity;
	const bool experimental = m_VR->ExperimentalPortalOrientation();
	const auto portalRotation = experimental && localPlayer ?
		ReadPortalRotation(a2) : std::nullopt;

	const std::uint32_t viewOffsetField = m_Game->m_Offsets->m_PlayerFields.viewOffsetZ;
	PortalDiagnostics::Snapshot stateBefore;
	if (localPlayer)
		ReadPlayerPortalState(pBaseEntity, stateBefore, m_Game->m_BaseClient, viewOffsetField);

	QAngle angAbsRotationBefore;
	m_Game->m_EngineClient->GetViewAngles(angAbsRotationBefore);

	hkPlayerPortalled.fOriginal(ecx, a2, a3);
	if (localPlayer)
		m_VR->ResetRoomscale();

	QAngle angAbsRotationAfter;
	m_Game->m_EngineClient->GetViewAngles(angAbsRotationAfter);
	if (localPlayer) {
		PortalDiagnostics::Snapshot stateAfter;
		ReadPlayerPortalState(pBaseEntity, stateAfter, m_Game->m_BaseClient, viewOffsetField);
		LogPortalCrossing(pBaseEntity, a2, angAbsRotationBefore, angAbsRotationAfter, stateBefore, stateAfter);
	}

	if (experimental && localPlayer) {
		m_VR->QueuePortalTraversal(reinterpret_cast<std::uintptr_t>(pBaseEntity),
			reinterpret_cast<std::uintptr_t>(a2), portalRotation);
	} else if (!experimental && angAbsRotationBefore != angAbsRotationAfter) {
		m_VR->m_PortalRotationOffset = angAbsRotationAfter - angAbsRotationBefore;
		m_VR->m_ApplyPortalRotationOffset = true;
	}

	return;
}

bool Hooks::ScreenTransform(const Vector& point, Vector* pScreen, int width, int height)
{
	bool retval = ClipTransform(point, pScreen);

	pScreen->x = 0.5f * (pScreen->x + 1.0f) * width;
	pScreen->y = 0.5f * (-pScreen->y + 1.0f) * height;

	return retval;
}

// Game instructor hints. CLocatorPanel lays hints out on ScreenWidth() x
// ScreenHeight(), but the caption overlay shows only the Source window crop
// of the HUD capture: while the locator paints there, GetHudSize reports the
// window and world-anchored hints are projected onto the overlay plane.
static struct {
	bool active = false;
	int width = 0, height = 0;
} s_HintCanvas;
static const void *s_HintTarget = nullptr; // CLocatorTarget inside CLocatorPanel::DrawTarget
static InstructorHints::TargetTable s_HintTargets;
static constexpr char kHintKeyIcon[] = "icon_key_generic"; // square key cap, replaced by the glyph

// VR icon textures, scaled on the CPU to the hint icon's exact size and drawn
// 1:1 through the verified VGUI surface ABI, so no filtering blurs the letters.
class HintGlyphPainter
{
public:
	bool Draw(Game *game, const InstructorHints::Glyph &glyph, int x, int y, int w, int h, int alpha)
	{
		const int side = (std::min)(w, h);
		if (side <= 0 || side > 512 || !Ready(game))
			return false;
		const int texture = Texture(glyph, side);
		if (texture <= 0)
			return false;
		const int left = x + (w - side) / 2, top = y + (h - side) / 2;
		m_Api.DrawSetColor(255, 255, 255, alpha);
		m_Api.DrawSetTexture(texture);
		m_Api.DrawTexturedRect(left, top, left + side, top + side);
		return true;
	}

	bool Ready(Game *game)
	{
		if (m_Tried)
			return m_Ready;
		m_Tried = true;
		std::string failure;
		m_Ready = m_Api.ResolveTextureDrawing(game->m_VguiSurface, failure);
		Logger::Write(m_Ready ? std::string("Instructor hint glyphs ready") :
			"Instructor hint glyphs unavailable: unverified VGUI " + failure + "; native key icons stay");
		return m_Ready;
	}

private:
	int Texture(const InstructorHints::Glyph &glyph, int side)
	{
		const int key = InstructorHints::GlyphKey(glyph);
		auto entry = std::find_if(m_Textures.begin(), m_Textures.end(),
			[key](const Entry &texture) { return texture.key == key; });
		if (entry == m_Textures.end()) {
			const int id = m_Api.CreateProceduralTextureID();
			Logger::Write(std::string("Instructor hint icon ") + InstructorHints::GlyphName(glyph) +
				": texture id " + std::to_string(id) + ", " + std::to_string(side) + " px");
			if (id <= 0)
				return 0;
			entry = m_Textures.insert(m_Textures.end(), Entry{key, id, 0});
		}
		if (entry->side != side) {
			// Pulsing hints resize their icon: upload again at the new size.
			const auto rgba = InstructorHints::RenderGlyph(glyph, side);
			m_Api.DrawSetTextureRGBA(entry->id, rgba.data(), side, side);
			entry->side = side;
		}
		return entry->id;
	}

	struct Entry { int key, id, side; };
	Portal2Vgui::Api m_Api;
	bool m_Tried = false, m_Ready = false;
	std::vector<Entry> m_Textures;
};
static HintGlyphPainter s_HintGlyphPainter;

int __fastcall Hooks::dDrawSelf(void* ecx, void* edx, int x, int y, int w, int h, const void* clr, float flApparentZ) {
	if (!RuntimePublished()) return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);
	if (s_HintTarget) {
		// UseBindingImage swapped this target's key icon for the plain key cap.
		const auto glyph = s_HintTargets.GlyphFor(s_HintTarget);
		const auto identity = glyph ? ReadSourceHudTextureIdentity(ecx) : std::nullopt;
		const int alpha = clr ? static_cast<const std::uint8_t *>(clr)[3] : 255;
		if (identity && std::strcmp(identity->shortName.data(), kHintKeyIcon) == 0 &&
			s_HintGlyphPainter.Draw(m_Game, *glyph, x, y, w, h, alpha))
			return 0;
	}
    if (!m_VR->m_Config.showSourceCrosshair && (m_VR->m_AimMode == 0 || m_VR->m_AimMode == 1) &&
        m_ActiveAimEyeView && m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid &&
        m_VR->m_CreatedVRTextures && m_Game->m_EngineClient->IsInGame() &&
        !m_Game->m_VguiSurface->IsCursorVisible() && !m_ExplicitHudCaptureActive && !m_HudTargetActive) {
        // Keep Source ShouldDraw and every Portal status sprite. This option
        // controls only recognized generic flat HUD artwork in legacy eyes.
        const auto identity = ReadSourceHudTextureIdentity(ecx);
        if (identity) {
            IMatRenderContext *context = m_Game->m_MaterialSystem->GetRenderContext();
            if (context) {
                const bool verified = CheckRenderContextAbi(context) != Portal2MaterialAbi::Kind::Unsupported;
                ITexture *eyeTarget = m_ActiveAimEye == 1 ? m_VR->m_LeftEyeTexture :
                    m_ActiveAimEye == 2 ? m_VR->m_RightEyeTexture : nullptr;
                const bool matches = verified && eyeTarget && context->GetRenderTarget() == eyeTarget;
                context->Release();
                const EyeHud::GameplayScope scope{true, true, true, true, true, false, true, matches, verified};
                if (EyeHud::ShouldHideFlatCrosshair(scope, false, m_VR->m_AimMode,
                        identity->shortName.data(), identity->textureFile.data()))
                    return 0;
            }
        }
    }
	//std::cout << "dDrawSelf - X: " << x << ", Y: " << y << ", W: " << w << ", H: " << h << ", Z: " << flApparentZ << "\n";

	//int playerIndex = m_Game->m_EngineClient->GetLocalPlayer();

	//auto viewport = m_Game->m_ClientMode->GetViewport();

	int newX = x;
	int	newY = y;

	if (m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid &&
		m_VR->m_RightControllerPose.valid && m_VR->m_AimMode == 2 &&
		m_Game->m_EngineClient->IsInGame() && !m_Game->m_VguiSurface->IsCursorVisible())
	{
		int windowWidth, windowHeight;
		IMatRenderContext* context = m_Game->m_MaterialSystem->GetRenderContext();
		if (!context)
			return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);
		if (CheckRenderContextAbi(context) == Portal2MaterialAbi::Kind::Unsupported) {
			context->Release();
			return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);
		}
		context->GetWindowSize(windowWidth, windowHeight);
		int viewportX = 0, viewportY = 0, viewportWidth = 0, viewportHeight = 0;
		context->GetViewport(viewportX, viewportY, viewportWidth, viewportHeight);
		ITexture *currentTarget = context->GetRenderTarget();
		context->Release();
		const auto sourceIdentity = ReadSourceHudTextureIdentity(ecx);
		if (!sourceIdentity || !AimFeedback::IsReticleIconName(
			sourceIdentity->shortName.data(), sourceIdentity->textureFile.data()))
			return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);
		// Captions are a separate HMD overlay, not the reticle's world-hit plane.
		// Do not duplicate portal icons into that crop after drawing them per eye.
		if (m_ExplicitHudCaptureActive || m_HudTargetActive) {
			if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::NativeReticleCaptureSuppressed))
				Logger::Write("Portal reticle excluded from caption overlay; native status is drawn per eye");
			return 0;
		}
		if (!m_ActiveAimEyeView)
			return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);

		if (m_VR->m_Config.experimentalStereoReticle) {
			// Source selects the actual portal status icon and color. Draw the same
			// atlas subrectangle into the active eye only when its engine ABI matches.
			if (!AimFeedback::IsCenteredReticleSprite(x, y, w, h, windowWidth, windowHeight) &&
				!AimFeedback::IsCenteredReticleSprite(x, y, w, h,
					m_ActiveAimEyeView->width, m_ActiveAimEyeView->height))
				return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);
			const auto identity = ReadSourceHudTextureIdentity(ecx);
			const bool isReticle = identity && AimFeedback::IsReticleIconName(
				identity->shortName.data(), identity->textureFile.data());
			if (!isReticle) {
				if (m_VR->m_RenderDiagnostics.First(
					RenderDiagnosticEvent::CrosshairWorldUnknownIcon)) {
					Logger::Write(std::string("Experimental stereo reticle: centered Source icon left unchanged, ") +
						(identity ? DescribeHudTexture(*identity) : "identity unreadable"));
				}
				return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);
			}
			const bool leftPortalIcon = AimFeedback::ContainsAsciiInsensitive(
				identity->shortName.data(), "portal_crosshair_left");
			const bool rightPortalIcon = AimFeedback::ContainsAsciiInsensitive(
				identity->shortName.data(), "portal_crosshair_right");
			const bool invalidPortalIcon = AimFeedback::ContainsAsciiInsensitive(
				identity->shortName.data(), "_invalid");
			const auto icon = leftPortalIcon ?
				(invalidPortalIcon ? ReticleTelemetry::Icon::LeftInvalid :
				 ReticleTelemetry::Icon::LeftValid) :
				rightPortalIcon ?
				(invalidPortalIcon ? ReticleTelemetry::Icon::RightInvalid :
				 ReticleTelemetry::Icon::RightValid) : ReticleTelemetry::Icon::Other;
			Vector forward, right, up;
			const Vector &viewAngles = m_ActiveAimEyeView->angles;
			const QAngle eyeAngles(viewAngles.x, viewAngles.y, viewAngles.z);
			QAngle::AngleVectors(eyeAngles, &forward, &right, &up);
			const auto projected = AimFeedback::ProjectReticleSpriteToEye(
				m_VR->m_AimPos, m_ActiveAimEyeView->origin, forward, right, up,
				m_ActiveAimEyeView->fov, m_ActiveAimEyeView->m_flAspectRatio,
				m_ActiveAimEyeView->width, m_ActiveAimEyeView->height,
				x, y, w, h, windowWidth, windowHeight);
			if (!projected) {
                RecordReticleDraw(m_VR->m_Config.verboseDiagnostics, m_ActiveAimEye, icon, -1,
					ReticleTelemetry::Result::ProjectedOutside);
				if (m_VR->m_RenderDiagnostics.First(
					RenderDiagnosticEvent::CrosshairWorldProjectionSkipped))
					Logger::Write("Experimental stereo reticle: center sprite outside eye viewport; skipped");
				return 0;
			}
			const auto atlas = ReadSourceHudTextureAtlas(ecx);
			ReticleMaterialDrawResult result = ReticleMaterialDrawResult::AtlasUnavailable;
			int sourceAlpha = -1;
			if (atlas) {
				ITexture *eyeTarget = m_ActiveAimEye == 1 ?
					m_VR->m_LeftEyeTexture : m_VR->m_RightEyeTexture;
				result = DrawSourceReticleInEye(m_Game, *identity, *atlas, eyeTarget,
					*projected, w, h, m_ActiveAimEyeView->width,
					m_ActiveAimEyeView->height, clr, &sourceAlpha);
			}
            RecordReticleDraw(m_VR->m_Config.verboseDiagnostics, m_ActiveAimEye, icon, sourceAlpha,
				result == ReticleMaterialDrawResult::Drawn ?
					ReticleTelemetry::Result::Drawn : ReticleTelemetry::Result::Failed);
			const auto event = m_ActiveAimEye == 1 ?
				RenderDiagnosticEvent::CrosshairWorldLeftEye :
				RenderDiagnosticEvent::CrosshairWorldRightEye;
			if (result == ReticleMaterialDrawResult::Drawn) {
				if (m_VR->m_RenderDiagnostics.First(event))
					Logger::Write(std::string("Experimental stereo reticle: original Source atlas submitted in ") +
						(m_ActiveAimEye == 1 ? "left" : "right") + " eye at " +
						std::to_string(projected->x) + "," + std::to_string(projected->y) +
						" " + DescribeHudTexture(*identity) +
						"; actual VR visibility remains unverified");
				return 0;
			}
			RenderDiagnosticEvent failureEvent = RenderDiagnosticEvent::CrosshairDirectAtlasUnavailable;
			switch (result) {
			case ReticleMaterialDrawResult::MaterialUnavailable:
				failureEvent = RenderDiagnosticEvent::CrosshairDirectMaterialUnavailable;
				break;
			case ReticleMaterialDrawResult::EyeTargetUnavailable:
				failureEvent = RenderDiagnosticEvent::CrosshairDirectEyeTargetUnavailable;
				break;
			case ReticleMaterialDrawResult::ViewportUnavailable:
				failureEvent = RenderDiagnosticEvent::CrosshairDirectViewportUnavailable;
				break;
			case ReticleMaterialDrawResult::ColorUnavailable:
				failureEvent = RenderDiagnosticEvent::CrosshairDirectColorUnavailable;
				break;
			case ReticleMaterialDrawResult::AbiUnsupported:
				failureEvent = RenderDiagnosticEvent::CrosshairDirectAbiUnsupported;
				break;
			default:
				break;
			}
			if (m_VR->m_RenderDiagnostics.First(failureEvent))
				Logger::Write("Experimental stereo reticle: direct Source atlas draw unavailable (" +
					std::string(ReticleDrawFailureName(result)) +
					"); native desktop draw retained; " + DescribeHudTexture(*identity));
			return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);
		}

		// Native VGUI StartDrawing uses the active eye's ortho/viewport, but
		// PushMakeCurrent still clips to the cached desktop HUD panel. Use the
		// actual eye view, not engine ClipTransform's cached desktop/HUD view.
		Vector forward, right, up;
		const auto &eye = *m_ActiveAimEyeView;
		QAngle::AngleVectors(QAngle(eye.angles.x, eye.angles.y, eye.angles.z), &forward, &right, &up);
		const auto projected = AimFeedback::ProjectReticleSpriteToEye(
			m_VR->m_AimPos, eye.origin, forward, right, up, eye.fov, eye.m_flAspectRatio,
			eye.width, eye.height, x, y, w, h, windowWidth, windowHeight);
		if (!projected)
			return 0;
		const auto hit = AimFeedback::ProjectWorldToEye(m_VR->m_AimPos, eye.origin, forward, right, up,
			eye.fov, eye.m_flAspectRatio, eye.width, eye.height);
		const auto layout = hit ? NativeReticle::ScaleLayout(*projected, *hit, w, h,
			m_ActiveReticleScale) : std::nullopt;
		if (!layout)
			return 0;
		auto surface = PrepareNativeReticleSurface(m_Game->m_VguiSurface);
		const auto position = surface ? NativeReticle::SurfacePosition(layout->position,
			surface->translation[0], surface->translation[1]) : std::nullopt;
		ITexture *eyeTarget = m_ActiveAimEye == 1 ? m_VR->m_LeftEyeTexture : m_VR->m_RightEyeTexture;
		if (!position || currentTarget != eyeTarget || viewportX != 0 || viewportY != 0 ||
			viewportWidth != eye.width || viewportHeight != eye.height) {
			if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::NativeReticleUnavailable))
				Logger::Write("Native Portal reticle correction unavailable: surface ABI or active eye viewport mismatch; native draw retained");
			return hkDrawSelf.fOriginal(ecx, x, y, w, h, clr, flApparentZ);
		}
		if (m_VR->m_RenderDiagnostics.First(RenderDiagnosticEvent::NativeReticleDraw))
			Logger::Write("Native Portal reticle: original DrawSelf with explicit eye projection; clip=" +
				std::to_string(surface->previous.left) + "," + std::to_string(surface->previous.top) + "," +
				std::to_string(surface->previous.right) + "," + std::to_string(surface->previous.bottom) +
				" -> " + std::to_string(eye.width) + "x" + std::to_string(eye.height) +
				"; Source artwork/status/alpha retained");
		NativeReticle::ClipScope<NativeReticleSurface> clip(*surface, surface->previous,
			{0, 0, eye.width, eye.height});
		return hkDrawSelf.fOriginal(ecx, position->x, position->y, layout->width, layout->height, clr, flApparentZ);
	}

	return hkDrawSelf.fOriginal(ecx, newX, newY, w, h, clr, flApparentZ);
}

void __cdecl Hooks::dGetHudSize(int& w, int& h) {
	hkGetHudSize.fOriginal(w, h);
	if (s_HintCanvas.active) {
		w = s_HintCanvas.width;
		h = s_HintCanvas.height;
	}
}

bool __fastcall Hooks::dUpdateObject(void* ecx, void* edx, void* pPlayer, float flError, bool bIsTeleport) {
	if (!RuntimePublished()) return hkUpdateObject.fOriginal(ecx, pPlayer, flError, bIsTeleport);
	bool wasTrue = m_VR->m_OverrideEyeAngles;

	m_VR->m_OverrideEyeAngles = true;

	const bool localPlayer = IsLocalPlayerEntity(pPlayer);
	const bool anchored = localPlayer && m_VR->BeginHeldAnchor(ecx);
	if (anchored)
		flError *= HeldObject::kAnchorErrorScale;

	bool value = hkUpdateObject.fOriginal(ecx, pPlayer, flError, bIsTeleport);

	if (anchored)
		m_VR->EndHeldAnchor();

	if (!wasTrue)
		m_VR->m_OverrideEyeAngles = false;

	if (localPlayer) {
		if (value)
			m_VR->NoteHeldObjectUpdate();
		m_VR->NoteGrabController(ecx, flError, value, false);
	}

	return value;
}

// Laser cubes and turrets take their carry rotation from the player's transform, which follows
// the head. A laser cube subtracts the eye pitch, so a gun eye with a head transform tilts it.
bool __cdecl Hooks::dGetPreferredCarryAngles(void* pObject, void* pPlayer, const void* localToWorld, void* outAngles) {
	if (!RuntimePublished() || !m_VR->m_HeldAnchorActive)
		return hkGetPreferredCarryAngles.fOriginal(pObject, pPlayer, localToWorld, outAngles);

	const QAngle& eye = m_VR->m_HeldAnchorEye;
	const HeldObject::RotationFrame gunFrame = HeldObject::MakeRotationFrame({ eye.x, eye.y, eye.z });
	return hkGetPreferredCarryAngles.fOriginal(pObject, pPlayer, &gunFrame, outAngles);
}

bool __fastcall Hooks::dUpdateObjectVM(void* ecx, void* edx, void* pPlayer, float flError) {
	if (!RuntimePublished()) return hkUpdateObjectVM.fOriginal(ecx, pPlayer, flError);
	bool wasTrue = m_VR->m_OverrideEyeAngles;

	m_VR->m_OverrideEyeAngles = true;

	bool value = hkUpdateObjectVM.fOriginal(ecx, pPlayer, flError);

	if (!wasTrue)
		m_VR->m_OverrideEyeAngles = false;

	if (IsLocalPlayerEntity(pPlayer)) {
		if (value)
			m_VR->NoteHeldObjectUpdate();
		m_VR->NoteGrabController(ecx, flError, value, true);
	}

	return value;
}

void __fastcall Hooks::dPaintTraverseEx(void *ecx, void *edx, std::uintptr_t panel, bool paintPopups)
{
	hkPaintTraverseEx.fOriginal(ecx, panel, paintPopups);
	if (RuntimePublished())
		m_VR->m_OptionsMenu.Paint(panel, paintPopups);
}

void __cdecl Hooks::dRumbleEffect(int splitSlot, int index, int data, int flags) {
	hkRumbleEffect.fOriginal(splitSlot, index, data, flags);
	if (!RuntimePublished()) return;
	m_VR->QueueNativeRumble(splitSlot, index & 0xff, data & 0xff, flags & 0xff);
}

void __fastcall Hooks::dPropButtonPress(void* ecx, void* edx, void* pActivator) {
	if (!RuntimePublished()) return hkPropButtonPress.fOriginal(ecx, pActivator);
	// Offsets are pinned by the PropButtonPress signature.
	const auto *button = static_cast<const unsigned char *>(ecx);
	const bool locked = button[0x514] != 0;
	const bool idle = *reinterpret_cast<const int *>(button + 0x3BC) ==
		*reinterpret_cast<const int *>(button + 0x530);
	hkPropButtonPress.fOriginal(ecx, pActivator);
	if (!IsLocalPlayerEntity(pActivator)) return;
	if (locked)
		m_VR->QueueHapticEvent(Haptics::Event::ButtonLocked);
	else if (idle)
		m_VR->QueueHapticEvent(Haptics::Event::Button);
}

void __fastcall Hooks::dFloorButtonPress(void* ecx, void* edx, void* pActivator) {
	if (!RuntimePublished()) return hkFloorButtonPress.fOriginal(ecx, pActivator);
	// The pressed flag offset is pinned by the FloorButtonPress signature.
	const bool wasPressed = static_cast<const unsigned char *>(ecx)[0x6E0] != 0;
	hkFloorButtonPress.fOriginal(ecx, pActivator);
	if (!wasPressed)
		m_VR->QueueHapticEvent(Haptics::Event::FloorPress);
}

void __fastcall Hooks::dFloorButtonUnpress(void* ecx, void* edx, void* pActivator) {
	if (!RuntimePublished()) return hkFloorButtonUnpress.fOriginal(ecx, pActivator);
	const bool wasPressed = static_cast<const unsigned char *>(ecx)[0x6E0] != 0;
	hkFloorButtonUnpress.fOriginal(ecx, pActivator);
	if (wasPressed)
		m_VR->QueueHapticEvent(Haptics::Event::FloorRelease);
}

// This is CPlayerBase, do we also need to hook CPortalPlayer? can the same function be used by both?
// This works for release, but why was it crashing before??? TODO: buy a c++ book...
QAngle& __fastcall Hooks::dEyeAngles(void* ecx, void* edx) {
	if (!RuntimePublished()) return hkEyeAngles.fOriginal(ecx);
	if (m_VR->m_OverrideEyeAngles) {
		int localIndex = m_Game->m_EngineClient->GetLocalPlayer();
		int index = EntityIndex(ecx);
		if (!ValidPlayerSlot(m_Game, index)) return hkEyeAngles.fOriginal(ecx);

		auto& vrPlayer = m_Game->m_PlayersVRInfo[index];

		if (m_VR->m_IsVREnabled && m_VR->m_TrackingOutputValid && m_VR->m_RightControllerPose.valid && localIndex == index) {
			return m_VR->m_HeldAnchorActive ? m_VR->m_HeldAnchorEye : m_VR->GetRightControllerAbsAngleConst();
		}
		else if (vrPlayer.isUsingVR)
		{
			return vrPlayer.controllerAngle;
		}
	}

	return hkEyeAngles.fOriginal(ecx);
}

int __fastcall Hooks::dGetDefaultFOV(void* ecx, void* edx) {
	if (!RuntimePublished()) return hkGetDefaultFOV.fOriginal(ecx);
	return m_VR->m_Fov;
}

double __fastcall Hooks::dGetFOV(void* ecx, void* edx) {
	if (!RuntimePublished()) return hkGetFOV.fOriginal(ecx);
	return m_VR->m_Fov;
}

float __fastcall Hooks::dGetViewModelFOV(void* ecx, void* edx) {
	if (!RuntimePublished()) return hkGetViewModelFOV.fOriginal(ecx);
	return static_cast<float>(m_VR->m_Fov);
}

void __fastcall Hooks::dLocatorPaint(void *ecx, void *edx)
{
	if (!RuntimePublished() || !m_VR->m_IsVREnabled || !m_VR->m_Config.experimentalHudOverlay ||
		!m_Game->m_Hooks->m_HudCaptureHooksReady)
		return hkLocatorPaint.fOriginal(ecx);
	// Hints belong to the caption overlay. The eye passes would draw them again
	// at stereo-target coordinates and advance their fades twice per frame.
	if (m_ActiveAimEye != 0)
		return;
	if (!m_ExplicitHudCaptureActive)
		return hkLocatorPaint.fOriginal(ecx);
	int windowWidth = 0, windowHeight = 0;
	if (IMatRenderContext *context = m_Game->m_MaterialSystem->GetRenderContext()) {
		if (CheckRenderContextAbi(context) != Portal2MaterialAbi::Kind::Unsupported)
			context->GetWindowSize(windowWidth, windowHeight);
		context->Release();
	}
	// The overlay crop, clamped like HudCapture::WindowTextureCrop.
	windowWidth = (std::min)(windowWidth, static_cast<int>(m_VR->m_RenderWidth));
	windowHeight = (std::min)(windowHeight, static_cast<int>(m_VR->m_RenderHeight));
	if (windowWidth <= 0 || windowHeight <= 0)
		return hkLocatorPaint.fOriginal(ecx);
	s_HintCanvas = {true, windowWidth, windowHeight};
	hkLocatorPaint.fOriginal(ecx);
	s_HintCanvas = {};
}

void __fastcall Hooks::dLocatorDrawTarget(void *ecx, void *edx, void *target)
{
	s_HintTarget = target;
	hkLocatorDrawTarget.fOriginal(ecx, target);
	s_HintTarget = nullptr;
	// Once when it appears and once after its fade-in has settled.
	const std::uint32_t draws = s_HintCanvas.active ? s_HintTargets.CountDraw(target) : 0;
	if (draws != 1 && draws != 120)
		return;
	// CLocatorTarget fields as CLocatorPanel::DrawTarget leaves them in this game's
	// client.dll: icon centre x/y and size, then the effect flags.
	const auto &game = GameProfile::Current();
	std::int32_t fields[4]{};
	const auto *base = static_cast<const std::uint8_t *>(target);
	std::memcpy(&fields[0], base + game.locatorCentre, 3 * sizeof(std::int32_t));
	std::memcpy(&fields[3], base + game.locatorFlags, sizeof(std::int32_t));
	const char *binding = s_HintTargets.Binding(target);
	Logger::Write(std::string(draws == 1 ? "Instructor hint drawn: " : "Instructor hint settled: ") +
		(binding && *binding ? binding : "no binding") +
		((fields[3] & 0x100) ? ", static" : ", world") + " at " + std::to_string(fields[0]) + "," +
		std::to_string(fields[1]) + " size " + std::to_string(fields[2]) + " in " +
		std::to_string(s_HintCanvas.width) + "x" + std::to_string(s_HintCanvas.height) +
		(s_HintTargets.GlyphFor(target) ?
			std::string(", VR icon ") + InstructorHints::GlyphName(*s_HintTargets.GlyphFor(target)) :
			std::string(", Source icon")));
}

bool __cdecl Hooks::dGetVectorInScreenSpace(InstructorHints::Vec3 pos, int &x, int &y,
	const InstructorHints::Vec3 *offset)
{
	if (!s_HintCanvas.active)
		return hkGetVectorInScreenSpace.fOriginal(pos, x, y, offset);
	const InstructorHints::Vec3 world = offset ? pos + *offset : pos;
	const auto projection = m_VR->ProjectHintToHud(Vector(world.x, world.y, world.z),
		s_HintCanvas.width, s_HintCanvas.height);
	if (!projection.ready)
		return hkGetVectorInScreenSpace.fOriginal(pos, x, y, offset);
	if (!projection.point) {
		x = y = -640; // what Source reports for a target behind the view
		return false;
	}
	x = projection.point->x;
	y = projection.point->y;
	return true;
}

void __fastcall Hooks::dLocatorSetBinding(void *ecx, void *edx, const char *binding)
{
	s_HintTargets.SetBinding(ecx, binding);
	hkLocatorSetBinding.fOriginal(ecx, binding);
}

const char *__fastcall Hooks::dLocatorUseBindingImage(void *ecx, void *edx, char *iconName, size_t size)
{
	const char *label = hkLocatorUseBindingImage.fOriginal(ecx, iconName, size);
	std::optional<InstructorHints::Glyph> glyph;
	if (RuntimePublished() && iconName && size >= sizeof(kHintKeyIcon) && s_HintGlyphPainter.Ready(m_Game))
		glyph = m_VR->HintGlyphForBinding(s_HintTargets.Binding(ecx));
	s_HintTargets.SetGlyph(ecx, glyph);
	if (!glyph)
		return label;
	// The locator draws this key cap through CHudTexture::DrawSelf, where the
	// VR icon replaces it. No label, so no keyboard key name on top.
	std::memcpy(iconName, kHintKeyIcon, sizeof(kHintKeyIcon));
	return nullptr;
}

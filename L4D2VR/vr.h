#pragma once
#include "openvr.h"
#include "vector.h"
#include <chrono>
#include <atomic>
#include "digital_input.h"
#include "tracked_device.h"
#include "config.h"
#include "roomscale_motor.h"
#include "ui_input.h"
#include "haptics.h"
#include "held_object.h"
#include "physical_crouch.h"
#include "render_diagnostics.h"
#include "render_target_readiness.h"
#include "vr_resource_lifecycle.h"
#include "render_condition_diagnostics.h"
#include "menu_overlay_placement.h"
#include "caption_follow.h"
#include "instructor_hints.h"
#include "binocular_zoom.h"
#include "muzzle_origin.h"
#include "openvr_session.h"
#include "vr_options_menu.h"
#include "perf_stats.h"
#include "use_target.h"
#include "vr_world_menu.h"
#include "eye_mask.h"
#include "gun_models.h"
#include "gun_anchor.h"
#include <cstdint>
#include <filesystem>
#include <optional>

#define MAX_STR_LEN 256

class Game;
class C_BasePlayer;
struct IDirect3DTexture9;
struct IDirect3DSurface9;
struct IDirect3DDevice9;
struct IDirect3DVR9;
class ITexture;


struct TrackedDevicePoseData 
{
	bool valid = false;
	std::string TrackedDeviceName;
	Vector TrackedDevicePos;
	Vector TrackedDeviceVel;
	QAngle TrackedDeviceAng;
	QAngle TrackedDeviceAngVel;
};

class SharedTextureHolder
{
public:
	vr::VRVulkanTextureData_t m_VulkanData{};
	vr::Texture_t m_VRTexture{};
};

class VR
{
public:
	Game *m_Game = nullptr;
    IDirect3DDevice9 *m_D3DDevice = nullptr;
    IDirect3DVR9 *m_D3DVR = nullptr;
    bool OwnsD3DDevice(const IDirect3DDevice9 *device) const { return m_D3DDevice == device; }
    bool InvalidateD3DResources(bool deviceReset = true);
    bool DetachBackBufferOverlay(bool hide = true);
    bool RefreshBackBuffer(SharedTextureHolder& holder);
    void InvalidateTrackingOutput();
    void SuspendInputForRenderFailure();

	vr::IVRSystem *m_System = nullptr;
	vr::IVRInput *m_Input = nullptr;
	vr::IVROverlay *m_Overlay = nullptr;
	vr::IVRRenderModels *m_RenderModels = nullptr;

	vr::VROverlayHandle_t m_MainMenuHandle = vr::k_ulOverlayHandleInvalid;
	vr::VROverlayHandle_t m_HUDHandle = vr::k_ulOverlayHandleInvalid;
	bool m_HUDBoundsReady = false;
	bool m_WorldAimMarkerLogged = false;
	bool m_GunlessAimRingLogged = false;
	bool m_ServerRingHitLogged = false;
	bool m_AimOverlaysLive = false; // the ring or beam is in Source's debug overlay list
	// The server's gun ray from its last tick (NoteServerAim), for the gunless ring.
	Vector m_ServerAimDirection{0, 0, 0};
	Vector m_ServerAimNormal{0, 0, 1};
	float m_ServerAimDistance = 0.0f;
	bool m_ServerAimHit = false;
	std::chrono::steady_clock::time_point m_ServerAimAt{};
	std::uintptr_t m_HoverLoggedEntity = 0;
	int m_HoverLogLines = 0;
	std::uintptr_t m_UnseenLoggedEntity = 0;
	int m_UnseenLogLines = 0;
	bool m_WorldAimMarkerCadenceLogged = false;
	std::chrono::steady_clock::time_point m_LastWorldAimMarkerUpdate{};
	bool m_HUDCaptureLogged = false;
	unsigned m_HUDMissingCaptureFrames = 0;
	UiInput::MenuPointerState m_MenuPointerState;
	std::chrono::steady_clock::time_point m_NextMenuInputErrorLog{};
	std::chrono::steady_clock::time_point m_NextMenuPlacementLog{};
	std::chrono::steady_clock::time_point m_NextHapticErrorLog{};
	Haptics::ShotGate m_PortalShotHapticGate;
	Haptics::EventQueue m_GameHapticQueue;
	Haptics::HoldTracker m_HoldTracker;
	std::mutex m_HeldTraceMutex;
	HeldObject::Trace m_HeldTrace;
	HeldObject::Anchor m_HeldAnchor;
	std::chrono::steady_clock::time_point m_NextHoldPulse{};
	std::chrono::steady_clock::time_point m_RumbleLogWindow{};
	int m_RumbleLogLines = 0;
	unsigned m_ControllerUses = 0;
	unsigned m_ControllerUsesDropped = 0;
	UseTarget::Hover m_UseHover;
	bool m_PortalShotSupersededLogged = false;
	bool m_HapticOutputsAvailable = false;
	bool m_NativeRumbleHookActive = false;
	bool m_OpenVRStarted = false;
    Portal2VROpenVR::SessionLease m_OpenVRSession;
	int m_LastPoseError = 0;
	int m_LastInputError = 0;

	float m_HorizontalOffsetLeft;
	float m_VerticalOffsetLeft;
	float m_HorizontalOffsetRight;
	float m_VerticalOffsetRight;

	uint32_t m_RenderWidth;
	uint32_t m_RenderHeight;
	uint32_t m_AntiAliasing;
	uint32_t m_RenderWindow;
	float m_Aspect;
	float m_Fov;

	vr::VRTextureBounds_t m_TextureBounds[2];
	// Eye pixels the headset never shows, in eye render target pixels. Built
	// once at init; DXVK reads them after full depth clears of the eyes.
	std::vector<EyeMask::Rect> m_EyeMaskRects[2];
	// The part of each eye texture the compositor reads; Present resolves only this.
	EyeMask::Rect m_EyeVisibleRect[2];
	vr::TrackedDevicePose_t m_Poses[vr::k_unMaxTrackedDeviceCount];

	Vector m_EyeToHeadTransformPosLeft = { 0,0,0 };
	Vector m_EyeToHeadTransformPosRight = { 0,0,0 };

	Vector m_HmdForward;
	Vector m_HmdRight;
	Vector m_HmdUp;

	Vector m_HmdPosLocalInWorld = { 0,0,0 };

	Vector m_LeftControllerForward;
	Vector m_LeftControllerRight;
	Vector m_LeftControllerUp;

	Vector m_RightControllerForward;
	Vector m_RightControllerRight;
	Vector m_RightControllerUp;

	Vector m_ViewmodelForward;
	Vector m_ViewmodelRight;
	Vector m_ViewmodelUp;

	QAngle m_HmdAngAbs;

	Vector m_HmdPosRelativeRaw = { 0,0,0 };

	Vector m_HmdPosRelative = { 0,0,0 };

	Vector m_AimPos = { 0, 0, 0 };
    MuzzleOrigin::State m_MuzzleSample;
    std::atomic<bool> m_MuzzleSampleLogged{false};
    bool m_MuzzleWaitingLogged = false;
	bool m_Traced = false;

	Vector m_Center = { 0,0,0 };
	Vector m_SetupOrigin = { 0,0,0 };
	TrackingSpace::PlayspaceState m_Playspace;
	RoomscaleMotion::Observer m_RoomscaleObserver;
	RoomscaleMotion::Motor m_RoomscaleMotor;
	std::uint32_t m_GroundField = 0;     // C_BaseEntity::m_hGroundEntity
	std::uint32_t m_MoveParentField = 0; // C_BaseEntity::m_hNetworkMoveParent
	bool m_GroundFieldLooked = false;
	RoomscaleMotion::Ground GroundUnderPlayer(const void *player);
	std::optional<bool> m_LastRoomscaleEligibility;
	std::chrono::steady_clock::time_point m_NextRoomscaleEligibilityLog{};
	PortalOrientation::Coordinator m_PortalCoordinator;
	PortalOrientation::RigAnchor m_PortalRigAnchor;
	PortalOrientation::Rotation m_PortalEffectiveRotation;
	PortalOrientation::Mode m_ActivePortalMode = PortalOrientation::Mode::LegacyYaw;
	std::chrono::steady_clock::time_point m_NextPortalEventLog{};
	std::uint64_t m_PoseFetchSequence = 0; // increments only after a successful WaitGetPoses
	std::chrono::steady_clock::time_point m_NextRoomscaleSummary{};
	std::chrono::steady_clock::time_point m_NextRoomscaleAnomalyLog{};
	std::chrono::steady_clock::time_point m_NextRoomscaleTrackingLog{};
	bool m_TrackingOutputValid = false;
	bool m_HmdLostSinceLastValid = false;
	bool m_HasLastHmdOffset = false;
	Vector m_LastHmdOffsetUnits{0.0f, 0.0f, 0.0f};
	bool m_MovementFallbackActive = false;
	bool m_StandingHeightInactiveLogged = false;
	bool m_HasEyeHeight = false;
	bool m_EyeHeightWasInvalid = false;
	int m_EyeHeightPlayerIndex = -1;
	C_BasePlayer* m_EyeHeightPlayerEntity = nullptr;
	// Set when a new local player appears (a new map or a loaded save); ProcessInput then sends
	// the game profile's enterCommands once.
	std::atomic<bool> m_GameEnterCommandsPending{false};
	float m_LastEyeHeightUnits = 0.0f;
	PhysicalCrouch::State m_PhysicalCrouch;
	std::chrono::steady_clock::time_point m_PhysicalCrouchLastUpdate{};
	std::chrono::steady_clock::time_point m_PhysicalCrouchDuckTime{};
	std::chrono::steady_clock::time_point m_PhysicalCrouchCameraUpdate{};
	std::chrono::steady_clock::time_point m_PhysicalCrouchSettleTime{};
	float m_PhysicalCrouchHeadOffset = 0.0f;
	float m_PhysicalCrouchLastEye = 0.0f;
	float m_PhysicalCrouchMaxEyeStep = 0.0f;
	float m_PhysicalCrouchPeakDrop = 0.0f;
	bool m_PhysicalCrouchDuckedThisDip = false;
	bool m_PhysicalCrouchSourceDucked = false;

	float m_HeightOffset = 0.0;

	Vector m_LeftControllerPosAbs;											
	Vector m_LeftControllerPosRel{0.0f, 0.0f, 0.0f};
	bool m_LeftControllerOutputValid = false;
	QAngle m_LeftControllerAngAbs;
	Vector m_RightControllerPosRel;											
	QAngle m_RightControllerAngAbs;

	Vector m_ViewmodelPosOffset;
	QAngle m_ViewmodelAngOffset;

	Vector m_ViewmodelPosCustomOffset; // Custom (from config) viewmodel position offset applied on top of hardcoded ones
	// The loaded portal gun model whose grip applies (gun_models.h); null until one is read.
	const GunModels::Model *m_GunModel = nullptr;
	std::int32_t m_GunModelChecksum = 0;
	bool m_GunModelAbiChecked = false;
	bool m_GunModelAbiReady = false;
	// The IMaterial slots that hide the gun model's arms: 0 unchecked, 1 ready, -1 mismatched.
	int m_GunArmsAbi = 0;
	const void *m_GunArmsWrapperTable = nullptr;  // CMaterial_QueueFriendly
	const void *m_GunArmsMaterialTable = nullptr; // CMaterial
	bool m_GunArmsMissingLogged = false;
	// Thinking with Time Machine's tablet in the off hand (time_tablet.h): 0 unchecked, 1 ready,
	// -1 unavailable; then the client fields it writes, the entity found and its model index.
	int m_TabletAbi = 0;
	int m_TabletSequenceField = 0;
	int m_TabletModelIndexField = 0;
	int m_TabletMoveParentField = 0;
	int m_TabletEffectsField = 0;
	int m_TabletLocalOriginField = 0;
	int m_TabletLocalAnglesField = 0;
	int m_TabletEntity = 0;
	int m_TabletModelIndex = 0;
	bool m_TabletModelLogged = false;
	bool m_TabletArmsHidden = false;
	std::uint64_t m_TabletPlaced = 0;
	int m_TabletHidden = -1;           // last logged: 1 turned off by the game, 0 shown
	bool m_TabletLookedAt = false;
	vr::VROverlayHandle_t m_TabletCardHandle = vr::k_ulOverlayHandleInvalid;
	bool m_TabletCardShown = false;
	bool m_TabletCardFailed = false;
	int m_TabletCardGlyphs = -1;
	std::vector<std::uint8_t> m_TabletCardPixels;
    QAngle m_ViewmodelAngCustomOffset; // Custom (from config) viewmodel angle offset applied on top of hardcoded ones

	float m_Ipd;																	
	float m_EyeZ;

	Vector m_IntendedPositionOffset = { 0,0,0 };

	enum TextureID
	{
		Texture_None = -1,
		Texture_LeftEye,
		Texture_RightEye,
		Texture_HUD,
		Texture_Blank,
		Texture_Zoom
	};

	ITexture *m_LeftEyeTexture = nullptr;
	ITexture *m_RightEyeTexture = nullptr;
	ITexture *m_HUDTexture = nullptr;
	ITexture *m_BlankTexture = nullptr;
	ITexture *m_ZoomTexture = nullptr;

	IDirect3DSurface9 *m_D9LeftEyeSurface = nullptr;
	IDirect3DSurface9 *m_D9RightEyeSurface = nullptr;
	IDirect3DSurface9 *m_D9HUDSurface = nullptr;
	IDirect3DSurface9 *m_D9BlankSurface = nullptr;
	IDirect3DSurface9 *m_D9ZoomSurface = nullptr;

	SharedTextureHolder m_VKLeftEye;
	SharedTextureHolder m_VKRightEye;
	SharedTextureHolder m_VKBackBuffer;
	SharedTextureHolder m_VKHUD;
	SharedTextureHolder m_VKBlankTexture;
	SharedTextureHolder m_VKZoom;

	bool m_IsVREnabled = false;
	RenderDiagnosticGate m_RenderDiagnostics;
	RenderTargetDiagnosticGate m_RenderTargetDiagnostics;
	RenderConditionDiagnostics m_RenderConditions;
	VRResourceLifecycle m_ResourceLifecycle;
	MenuOverlayPlacement m_MenuOverlayPlacement;
	bool m_IsInitialized = false;
	bool m_RenderedNewFrame = false;
	bool m_RenderedHud = false;
	// Caption overlay placement in tracking space while HUDLazyFollow is on.
	bool m_HUDHeadLocked = true;
	CaptionFollow m_CaptionFollow;
	std::optional<CaptionFollow::Pose> m_HUDFollowPose; // last lazy-follow placement
	std::chrono::steady_clock::time_point m_HUDFollowLast;
	// The VR control bound to each hinted action, re-read every few seconds.
	struct HintGlyphCache {
		bool checked = false;
		std::chrono::steady_clock::time_point at;
		std::optional<InstructorHints::Glyph> glyph;
	};
	std::array<HintGlyphCache, static_cast<std::size_t>(InstructorHints::Action::Count)> m_HintGlyphs{};
	bool m_HUDAlphaBoostLogged = false;
	bool m_CreatedVRTextures = false;
    RenderTargetRetryState m_RenderTargetRetry;
	TextureID m_CreatingTextureID = Texture_None;

	bool m_PressedTurn = false;
	bool m_PushingThumbstick = false;
	bool m_PointerCreated = false;
	DigitalButtonState m_PrimaryAttackState;
	DigitalButtonState m_SecondaryAttackState;
	DigitalButtonState m_JumpState;
	DigitalButtonState m_CrouchState;
	DigitalButtonState m_UseState;
	DigitalButtonState m_ReloadState;
	DigitalButtonState m_GestureState;

	// action set
	vr::VRActionSetHandle_t m_ActionSet;
	vr::VRActiveActionSet_t m_ActiveActionSet;
	vr::VRActionSetHandle_t m_HapticActionSet = vr::k_ulInvalidActionSetHandle;
	vr::VRActiveActionSet_t m_ActiveHapticActionSet{};
	vr::VRActionHandle_t m_HapticLeft = vr::k_ulInvalidActionHandle;
	vr::VRActionHandle_t m_HapticRight = vr::k_ulInvalidActionHandle;

	// actions
	vr::VRActionHandle_t m_ActionJump;
	vr::VRActionHandle_t m_ActionPrimaryAttack;
	vr::VRActionHandle_t m_ActionSecondaryAttack;
	vr::VRActionHandle_t m_ActionReload;
	vr::VRActionHandle_t m_ActionWalk;
	vr::VRActionHandle_t m_ActionTurn;
	vr::VRActionHandle_t m_ActionUse;
	vr::VRActionHandle_t m_ActionNextItem;
	vr::VRActionHandle_t m_ActionPrevItem;
	vr::VRActionHandle_t m_ActionResetPosition;
	vr::VRActionHandle_t m_ActionCrouch;
	// Left-handed mode reads these instead: the same actions bound to the mirrored
	// trigger and grip, so the portal buttons sit on the hand holding the gun.
	vr::VRActionHandle_t m_ActionPrimaryAttackLeftHanded = vr::k_ulInvalidActionHandle;
	vr::VRActionHandle_t m_ActionSecondaryAttackLeftHanded = vr::k_ulInvalidActionHandle;
	vr::VRActionHandle_t m_ActionReloadLeftHanded = vr::k_ulInvalidActionHandle;
	vr::VRActionHandle_t m_ActionCrouchLeftHanded = vr::k_ulInvalidActionHandle;
	// Use moves to the gun hand's top button and Pause takes the right B.
	vr::VRActionHandle_t m_ActionUseLeftHanded = vr::k_ulInvalidActionHandle;
	vr::VRActionHandle_t m_PauseLeftHanded = vr::k_ulInvalidActionHandle;
	// SwapSticks: the zoom click follows turning to the left stick.
	vr::VRActionHandle_t m_ActionZoomSwappedSticks = vr::k_ulInvalidActionHandle;
	// Portal 2's gesture key (CoopGesture), on X: it stays on the left hand in both modes.
	vr::VRActionHandle_t m_ActionGesture = vr::k_ulInvalidActionHandle;
	int m_LeftHandedButtonsLogged = -1;
	int m_SwapSticksLogged = -1;
	vr::VRActionHandle_t m_ActionFlashlight;
	vr::VRActionHandle_t m_ActionActivateVR;
	vr::VRActionHandle_t m_MenuSelect;
	vr::VRActionHandle_t m_MenuBack;
	vr::VRActionHandle_t m_MenuUp;
	vr::VRActionHandle_t m_MenuDown;
	vr::VRActionHandle_t m_MenuLeft;
	vr::VRActionHandle_t m_MenuRight;
	vr::VRActionHandle_t m_Spray; 
	vr::VRActionHandle_t m_Scoreboard;
	vr::VRActionHandle_t m_ShowHUD;
	vr::VRActionHandle_t m_Pause;
	vr::VRActionHandle_t m_ActionZoom;

	// Binocular zoom (binocular_zoom.h), held on the right stick click.
	// Game-thread only, like the perf state below.
	vr::VROverlayHandle_t m_ZoomHandle = vr::k_ulOverlayHandleInvalid;
	BinocularZoom::Hold m_ZoomHold;
	BinocularZoom::Mask m_ZoomMask;
	bool m_ZoomRendered = false; // dRenderView drew the zoom target this frame
	bool m_ZoomMasked = false;   // and PresentEx cut it to the lens outline
	bool m_ZoomBindingLogged = false;
	std::uint32_t m_ZoomFrames = 0;
	double m_ZoomRenderMs = 0.0;
	double m_ZoomWorstMs = 0.0;
	std::chrono::steady_clock::time_point m_ZoomStart{};

	TrackedDevicePoseData m_HmdPose;
	TrackedDevicePoseData m_LeftControllerPose;
	TrackedDevicePoseData m_RightControllerPose;

	bool m_ApplyPortalRotationOffset = false;
	QAngle m_PortalRotationOffset = {0, 0, 0};
	QAngle m_RotationOffset = { 0, 0, 0 };
	bool m_OverrideEyeAngles = false;
	bool m_HeldAnchorActive = false;
	QAngle m_HeldAnchorEye = { 0, 0, 0 };
	Vector m_HeldAnchorStart = { 0, 0, 0 };
	std::chrono::steady_clock::time_point m_PrevFrameTime;

	float m_TurnSpeed = 0.15f;
	bool m_SnapTurning = false;
	float m_SnapTurnAngle = 45.0f;
	bool m_LeftHanded = false;
	bool m_SwapSticks = false;
	float m_VRScale = 43.2f;
	float m_IpdScale = 1.0f;
	bool m_6DOF = true;
	float m_HudDistance = 1.3f;
	float m_HudSize = 4.0f;
	bool m_HudAlwaysVisible = false;
	int m_AimMode = 2;
	ConfigSnapshot m_Config;
	std::filesystem::file_time_type m_ConfigLastModified{};
	std::chrono::steady_clock::time_point m_NextConfigCheck{};
	// Options > VR writes VR/ingame_settings.txt, layered over config.txt.
	VrOptionsMenu m_OptionsMenu;
	WorldMenu m_WorldMenu;
	bool m_PauseViewAnchored = false;
	Vector m_PauseHmdOffset = { 0,0,0 };
	VrSettings::Overrides m_SettingsOverrides;
	std::filesystem::file_time_type m_SettingsLastModified{};

	// Automatic performance log (VR/config.txt PerfLog). Everything below is
	// touched only from the game thread: with mat_queue_mode 0 RenderView,
	// PresentEx and Update all run there.
	PerfStats::Window m_PerfWindow;
	std::chrono::steady_clock::time_point m_PerfWindowStart{};
	std::chrono::steady_clock::time_point m_PerfLastUpdateStart{};
	// Waits inside the frame interval that ends at the next Update: the GPU
	// drain of this Present and the WaitGetPoses of the previous Update.
	double m_PerfPendingDrainMs = 0.0;
	double m_PerfLastWaitPosesMs = 0.0;
	double m_PerfLastPairMs = 0.0;
	double m_PerfLastSubmitMs = 0.0;
	PerfStats::FrameBreakdown m_PerfWorstFrame{};
	std::uint32_t m_PerfLongFrames = 0;
	std::uint32_t m_PerfFrames = 0;
	std::uint32_t m_PerfStereoFrames = 0;
	std::uint32_t m_PerfInGameFrames = 0;
	std::uint32_t m_PerfMenuFrames = 0;
	std::uint32_t m_PerfLevelLoads = 0;
	std::uint32_t m_PerfLastTimingFrameIndex = 0;
	PerfStats::CompositorCounts m_PerfCountsStart{};
	bool m_PerfHaveCounts = false;
	bool m_PerfWasInGame = false;
	float m_PerfDisplayHz = 0.0f;
	std::uint32_t m_PerfFastFrames = 0;
	std::uint32_t m_PerfShadowReused = 0; // stereo frames whose right eye used the left eye's shadow maps
	std::uint32_t m_PerfShadowSplit = 0;  // frames that could not (eyes on two sides of a portal)
	PerfStats::CompilerActivity m_PerfCompiler;
	bool m_PerfFrameCompilerBusy = false;
	std::uint32_t m_PerfLongBusyFrames = 0;
	GunAnchor::Trail m_PerfGunTrail;
	PerfStats::AbSchedule m_PerfAb;
	PerfStats::AddressSpaceWatch m_AddressSpaceWatch;
	// Explicit timing: SteamVR's GPU clock for a frame starts at this call,
	// made just before the frame's first eye. Fixed at startup, as OpenVR wants
	// the mode set before the first WaitGetPoses.
	bool m_ExplicitTiming = false;
	bool m_FrameTimingPending = false;
	std::uint32_t m_LastFrameTimingError = 0;
	void SubmitFrameTiming();
	void PerfRecord(PerfStats::Metric metric, double milliseconds);
	void PerfNotePresent(double presentMs, double drainMs, bool fastSubmit);
	// See gun_anchor.h; called by RenderView before it moves m_SetupOrigin to this frame's eye.
	void PerfNoteGunAnchor(float oldTrail, float newTrail);
	// DXVK's compiler counters, read by PresentEx while the perf log is on.
	void PerfNoteCompiler(const PerfStats::CompilerCounts &counts);
	// Surfaces this frame submits without a device drain (eyes, HUD, zoom), or
	// 0 when the frame must drain: menus, MSAA eyes, GpuDrainEachFrame=true.
	// Two eyes, HUD, zoom and the three in-world menu panels.
	static constexpr unsigned int kMaxSubmitSurfaces = 8;
	unsigned int FastSubmitSurfaces(IDirect3DSurface9 *(&surfaces)[kMaxSubmitSurfaces]) const;
	void PerfBeginFrame(std::chrono::steady_clock::time_point now);
	void PerfReadCompositorTiming();
	bool PerfReadCompositorCounts(PerfStats::CompositorCounts &counts);
	void PerfFlush(std::chrono::steady_clock::time_point now);
	void PerfAdvanceAb();
	int PerfAbPeriodSeconds() const;
	bool ShadowReuseWanted() const;
	void PerfNoteShadowReuse(bool reused);
	void CheckAddressSpace();
	void PerfReset();

	VR() {};
	VR(Game *game);
	~VR();
	bool SetActionManifest(const char *fileName);
	bool InstallApplicationManifest(const char *fileName);
	void Update();
	void SetScreenSizeOverride(bool bState);
	void CreateVRTextures();
	void SubmitVRTextures();
	bool RepositionOverlays();
	void CreateExperimentalHUDOverlay();
	void SubmitExperimentalHUDOverlay();
	bool PlaceExperimentalHUDOverlay();
	// Instructor hints in the caption overlay (instructor_hints.h).
	std::optional<InstructorHints::Glyph> HintGlyphForBinding(const char *binding);
	std::optional<InstructorHints::Glyph> GlyphForAction(vr::VRActionHandle_t handle, std::string &source,
		vr::EVRInputError &error, uint32_t &count);
	struct HintProjection {
		bool ready = false; // false: no overlay pose yet, keep Source's own projection
		std::optional<InstructorHints::ScreenPoint> point; // nullopt: behind the player
	};
	HintProjection ProjectHintToHud(const Vector &world, int windowWidth, int windowHeight);
	// Raises the captured caption alpha (HUDCaptionOpacityBoost) on the
	// device thread before Present hands the HUD surface to OpenVR.
	void BoostHUDAlpha(IDirect3DDevice9 *device);
	// Binocular zoom: dRenderView asks whether to draw the third view and
	// reports its cost; PresentEx cuts it to the lens outline; Update shows it.
	bool ZoomViewWanted() const;
	float ZoomFovDegrees() const;
	void NoteZoomRendered(double milliseconds);
	void MaskZoomView(IDirect3DDevice9 *device);
	void CreateZoomOverlay();
	void SubmitZoomOverlay();
	void ProcessZoomInput();
	void EndZoom(const char *reason);
	void GetPoses();
	bool UpdatePosesAndActions();
	void GetViewParameters();
	void ProcessMenuInput();
	void SendMenuMouse(UiInput::MouseTransition transition);
	void ReleaseMenuMouse();
	void ProcessInput();
	void QueuePortalShotHaptic();
	void DispatchPortalShotHaptic(bool actionsReady);
	bool GameHapticsEnabled() const;
	bool ControllerUseWanted() const;
	bool WorldMenuWanted() const;
	void NoteControllerUse() { ++m_ControllerUses; }
	// A press whose pick the gun's ray did not reach (the game's wide search found it).
	void NoteControllerUseDropped() { ++m_ControllerUsesDropped; }
	void NoteUseHover(void *entity);
	void NoteUnseenUseTarget(const void *entity);
	void NoteServerAim(const Vector &direction, float distance, const Vector &normal, bool hit);
	void QueueNativeRumble(int slot, int index, int data, int flags);
	void QueueHapticEvent(Haptics::Event event);
	void NoteHeldObjectUpdate();
	bool BeginHeldAnchor(void *controller);
	void EndHeldAnchor();
	void NoteGrabController(const void *controller, float maxError, bool kept, bool viewModel);
	void ApplyHeldObjectTuning();
	void PollHeldTrace(std::chrono::steady_clock::time_point now);
	void DispatchGameHaptics(bool actionsReady);
	void TriggerHapticPulse(const Haptics::Pulse &pulse);
	void ProcessViewActions();
	Vector GetMovementForward();
	const char *ProcessHeldAction(vr::VRActionHandle_t actionHandle, DigitalButtonState &state,
	                              const char *pressCommand, const char *releaseCommand);
	void ReleaseHeldActions();
	VMatrix VMatrixFromHmdMatrix(const vr::HmdMatrix34_t &hmdMat);
	vr::HmdMatrix34_t VMatrixToHmdMatrix(const VMatrix &vMat);
	vr::HmdMatrix34_t GetControllerTipMatrix(vr::ETrackedControllerRole controllerRole);
	bool CheckOverlayIntersectionForController(vr::VROverlayHandle_t overlayHandle, vr::ETrackedControllerRole controllerRole);
	QAngle GetRightControllerAbsAngle();
	QAngle& GetRightControllerAbsAngleConst();
	Vector GetRightControllerAbsPos();
	Vector GetRightControllerAbsPos(const Vector &setupOrigin);
	Vector GetRecommendedViewmodelAbsPos();
	// From a given eye instead of m_SetupOrigin: CalcViewModelView runs before RenderView sets
	// m_SetupOrigin for the frame (gun_anchor.h).
	Vector GetRecommendedViewmodelAbsPos(const Vector &setupOrigin);
	QAngle GetRecommendedViewmodelAbsAngle();
	void UpdateHMDAngles();
	void UpdateTracking();
	void UpdateGunModel();
	const GunModels::Model &GunModel() const;
	void *GunArmsMaterial();
	void UpdateTimeTablet();
	// Puts the time machine tablet on the off hand; RenderView calls it before the eyes draw.
	void PlaceTimeTablet();
	bool HoldTimeTablet();
	void ShowTimeControls(bool wanted);
	float UpdatePhysicalCrouch(C_BasePlayer *player);
	void UpdatePhysicalCrouchCamera();
	bool ExperimentalPortalOrientation() const;
	void QueuePortalTraversal(std::uintptr_t playerKey, std::uintptr_t portalKey,
	                          const std::optional<PortalOrientation::Rotation> &rotation);
	void ApplyPendingPortalOrientation(const Vector &renderOrigin);
	void ApplyPortalRigToDerivedPose();
	void ResetPortalOrientation();
	void ObserveRoomscaleCommand(int commandNumber);
	bool RoomscaleEnabled() const;
	bool RoomscaleEligible() const;
	void ResetRoomscale(bool recenter = false, bool newCommandStream = false);
	void UpdateRoomscaleRenderAnchor(const Vector &sourceAnchor);
	// RenderView, after the anchor update: aim line and ring from this frame's eye, like the gun.
	void UpdateRenderAim();
	GunAnchor::AimSchedule m_AimSchedule;
	std::optional<TrackingSpace::MoveAxes> GetRoomscaleCommand(int commandNumber, bool manualMovement);
	Vector GetHmdViewOffset();
	void UpdateAimFeedback(C_BasePlayer *localPlayer);
    void ResetMuzzleSample();
    void CaptureViewmodelMuzzle(const Vector &, const Vector &, const QAngle &);
    std::optional<Vector> GetAimBeamOrigin();
	Vector GetViewAngle();
	Vector GetViewOrigin(Vector setupOrigin);
	Vector GetViewOriginLeft(Vector setupOrigin);
	Vector GetViewOriginRight(Vector setupOrigin);
	bool PressedDigitalAction(vr::VRActionHandle_t &actionHandle, bool checkIfActionChanged = false);
	vr::VRActionHandle_t AlternateAction(bool wanted, vr::VRActionHandle_t usual, vr::VRActionHandle_t alternate);
	vr::VRActionHandle_t HandedAction(vr::VRActionHandle_t rightHanded, vr::VRActionHandle_t leftHanded)
	{
		return AlternateAction(m_LeftHanded, rightHanded, leftHanded);
	}
	vr::VRActionHandle_t PauseAction() { return HandedAction(m_Pause, m_PauseLeftHanded); }
	// Back or Pause pressed in a menu; the press that opened the menu is ignored until released.
	bool MenuBackPressed();
	bool m_MenuBackLatched = false;
	// SwapSticks reads each stick's action for the other job, so it follows custom bindings too.
	vr::VRActionHandle_t WalkAction() const { return m_SwapSticks ? m_ActionTurn : m_ActionWalk; }
	vr::VRActionHandle_t TurnAction() const { return m_SwapSticks ? m_ActionWalk : m_ActionTurn; }
	vr::VRActionHandle_t ZoomAction() { return AlternateAction(m_SwapSticks, m_ActionZoom, m_ActionZoomSwappedSticks); }
	bool GetAnalogActionData(vr::VRActionHandle_t actionHandle, vr::InputAnalogActionData_t &analogDataOut);
	void ResetPosition();
	void GetPoseData(vr::TrackedDevicePose_t &poseRaw, TrackedDevicePoseData &poseOut);
	void ParseConfigFile();
	bool WriteMenuSettings(const VrSettings::Overrides &overrides);
	bool ApplyMenuSetting(const std::string &key, const std::string &value);
	void ResetMenuSettings();
	Vector Trace(uint32_t* localPlayer, bool &didHit, Vector *normal = nullptr);
	void DrawGunlessAimRing(const Vector &hit, const Vector &normal, bool onTarget, float lifetime);
	Vector TraceEye(uint32_t* localPlayer, Vector cameraPos, Vector eyePos, QAngle& eyeAngle);
};

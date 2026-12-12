#include "../L4D2VR/digital_input.h"
#include "../L4D2VR/tracked_device.h"
#include "../L4D2VR/sigscanner.h"
#include "../L4D2VR/config.h"
#include "../L4D2VR/tracking_space.h"
#include "../L4D2VR/roomscale_motion.h"
#include "../L4D2VR/roomscale_motor.h"
#include "../L4D2VR/portal_orientation.h"
#include "../L4D2VR/ui_input.h"
#include "../L4D2VR/haptics.h"
#include "../L4D2VR/held_object.h"
#include "../L4D2VR/physical_crouch.h"
#include "../L4D2VR/viewport_readiness.h"
#include "../L4D2VR/render_target_readiness.h"
#include "../L4D2VR/runtime_publication.h"
#include "../L4D2VR/render_diagnostics.h"
#include "../L4D2VR/menu_overlay_placement.h"
#include "../L4D2VR/hud_capture.h"
#include "../L4D2VR/aim_feedback.h"
#include "../L4D2VR/render_context_abi.h"
#include "../L4D2VR/reticle_telemetry.h"
#include "../L4D2VR/viewmodel_alignment.h"
#include "../L4D2VR/muzzle_origin.h"
#include "../L4D2VR/native_reticle.h"
#include "../L4D2VR/shared_runtime_session.h"
#include "../L4D2VR/vr_settings.h"
#include "../L4D2VR/portal2_vgui.h"
#include "../L4D2VR/portal2_transition.h"
#include "../L4D2VR/perf_stats.h"
#include "../L4D2VR/logger.h"
#include "../L4D2VR/use_target.h"
#include "../L4D2VR/vr_menu_model.h"
#include "../L4D2VR/vr_menu_palette.h"
#include "../L4D2VR/model_info_abi.h"
#include "../L4D2VR/gun_models.h"
#include "../L4D2VR/portal_diagnostics.h"
#include "../L4D2VR/material_abi.h"
#include "../L4D2VR/shadow_depth_reuse.h"
#include "../L4D2VR/gun_anchor.h"
#include "../L4D2VR/full_gun_mount.h"
#include "../L4D2VR/stereo_random_replay.h"
#include "../L4D2VR/time_tablet.h"
#include "../L4D2VR/client_netvars.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>

static int failures = 0;

struct TestReticleCanvas
{
    NativeReticle::ClipRect rect{0, 0, 1280, 720};
    void SetClipRect(const NativeReticle::ClipRect &value) { rect = value; }
};

struct TestViewportEngine
{
    bool inGame = false;
    int calls = 0;
    bool IsInGame() { ++calls; return inGame; }
};

struct TestViewportGame
{
    TestViewportEngine *m_EngineClient = nullptr;
    struct TestViewportVr *m_VR = nullptr;
};

struct TestViewportVr
{
    bool m_IsInitialized = false;
};

struct TestPublishedGame
{
    bool m_Initialized = false;
};

static void expectCommand(const char* actual, const char* expected, const char* caseName)
{
    if ((actual == nullptr) != (expected == nullptr) ||
        (actual && std::strcmp(actual, expected) != 0)) {
        std::cerr << caseName << " failed\n";
        ++failures;
    }
}

static void expect(bool actual, bool expected, const char* caseName)
{
    if (actual != expected) {
        std::cerr << caseName << " failed\n";
        ++failures;
    }
}

static void expectInt(int actual, int expected, const char* caseName)
{
    if (actual != expected) {
        std::cerr << caseName << " failed: " << actual << " != " << expected << "\n";
        ++failures;
    }
}

static void expectNear(float actual, float expected, const char* caseName)
{
    if (!std::isfinite(actual) || std::fabs(actual - expected) > 0.0001f) {
        std::cerr << caseName << " failed: " << actual << " != " << expected << "\n";
        ++failures;
    }
}

static void expectVectorNear(const Vector &actual, const Vector &expected, const char* caseName)
{
    expectNear(actual.x, expected.x, caseName);
    expectNear(actual.y, expected.y, caseName);
    expectNear(actual.z, expected.z, caseName);
}

static void expectText(const std::string &actual, const std::string &expected, const char* caseName)
{
    if (actual != expected) {
        std::cerr << caseName << " failed: \"" << actual << "\" != \"" << expected << "\"\n";
        ++failures;
    }
}

static void expectRoughly(const Vector &actual, const Vector &expected, float tolerance, const char *caseName)
{
    const Vector d = actual - expected;
    const float distance = std::sqrt(DotProduct(d, d));
    if (!std::isfinite(distance) || distance > tolerance) {
        std::cerr << caseName << " failed: (" << actual.x << "," << actual.y << "," << actual.z << ") != ("
                  << expected.x << "," << expected.y << "," << expected.z << ")\n";
        ++failures;
    }
}

static void TestTimeTablet()
{
    using namespace TimeTablet;
    const Model &model = kTimeMachine;
    const Vector centre{model.screenCentre[0], model.screenCentre[1], model.screenCentre[2]};
    const Vector top{model.screenTop[0], model.screenTop[1], model.screenTop[2]};
    const Vector right{model.screenRight[0], model.screenRight[1], model.screenRight[2]};
    const Vector normal{model.screenNormal[0], model.screenNormal[1], model.screenNormal[2]};
    expect(std::fabs(DotProduct(top, normal)) < 0.002f && std::fabs(DotProduct(top, right)) < 0.002f &&
               std::fabs(DotProduct(right, normal)) < 0.002f, true, "the tablet's screen axes are perpendicular");
    expectRoughly(CrossProduct(top, normal), right, 0.002f, "the screen's right is top x normal, as seen from the front");

    // A hand somewhere, turned every way.
    const Frame hand = FromAngles(QAngle(-35.0f, 120.0f, 25.0f), Vector(100.0f, -40.0f, 60.0f));
    const Vector handRight = hand.left * -1.0f;
    const Frame held = HeldFrame(model, hand.origin, hand.forward, handRight, hand.up, false);
    expectRoughly(ToWorld(held, centre),
                  hand.origin + hand.forward * kHoldForward + handRight * kHoldAcross + hand.up * kHoldUp, 0.001f,
                  "the screen centre sits on the hand at the hold offset");
    expectRoughly(Rotate(held, normal), hand.up, 0.003f, "the screen faces out of the controller's top");
    expectRoughly(Rotate(held, top), hand.forward, 0.003f, "the screen's top points along the controller");
    expectRoughly(Rotate(held, right), handRight, 0.003f, "the left hand holds the tablet's left edge");
    expectRoughly(CrossProduct(held.forward, held.left), held.up, 0.001f, "the held frame is a rotation");
    const Frame mirrored = HeldFrame(model, hand.origin, hand.forward, handRight, hand.up, true);
    expectRoughly(ToWorld(mirrored, centre),
                  hand.origin + hand.forward * kHoldForward - handRight * kHoldAcross + hand.up * kHoldUp, 0.001f,
                  "the right hand holds it across its own palm");
    expectRoughly(Rotate(mirrored, normal), hand.up, 0.003f, "the right hand's screen faces the same way");

    // Angles round trip, and the local frame that lands a parented entity where it is wanted.
    const Frame back = FromAngles(Angles(held), held.origin);
    expectRoughly(back.forward, held.forward, 0.001f, "angles keep forward");
    expectRoughly(back.up, held.up, 0.001f, "angles keep up");
    const Frame parent = FromAngles(QAngle(5.0f, -70.0f, 3.0f), Vector(20.0f, 30.0f, -10.0f));
    const Frame local = FromAngles(QAngle(7.5f, -12.3f, -1.1f), Vector(-18.0f, 4.3f, -1.1f));
    const Frame absolute = Compose(parent, local);
    const Frame newLocal = LocalFor(local, absolute, held);
    const Frame landed = Compose(parent, FromAngles(Angles(newLocal), newLocal.origin));
    expectRoughly(landed.origin, held.origin, 0.001f, "the new local origin lands the entity on the hand");
    expectRoughly(landed.forward, held.forward, 0.001f, "the new local angles turn it as wanted");
    expectRoughly(landed.up, held.up, 0.001f, "the new local angles keep its up");
    const Frame round = Compose(Inverse(parent), parent);
    expectRoughly(round.origin, Vector(0.0f, 0.0f, 0.0f), 0.001f, "inverse undoes a frame");
    expectRoughly(round.forward, Vector(1.0f, 0.0f, 0.0f), 0.001f, "inverse undoes a turn");

    // The controls card, in the controller's own OpenVR axes (forward -z, right x, up y).
    const Vector cvrForward{0.0f, 0.0f, -1.0f}, cvrRight{1.0f, 0.0f, 0.0f}, cvrUp{0.0f, 1.0f, 0.0f};
    const Vector tiltedForward = VectorRotate(cvrForward, cvrRight, kHoldPitchDegrees);
    const Vector tiltedUp = VectorRotate(cvrUp, cvrRight, kHoldPitchDegrees);
    for (const bool rightHand : {false, true}) {
        const CardPlacement card = ControlsCard(model, cvrForward, cvrRight, cvrUp, rightHand, 4.0f);
        const Frame tablet = HeldFrame(model, {0.0f, 0.0f, 0.0f}, tiltedForward, cvrRight, tiltedUp, rightHand);
        const Vector screen = ToWorld(tablet, centre);
        expectRoughly(card.z, Rotate(tablet, normal), 0.003f, "the card faces the way the screen does");
        expectRoughly(card.y, Rotate(tablet, top), 0.003f, "the card's up is the screen's top");
        expectRoughly(CrossProduct(card.x, card.y), card.z, 0.001f, "the card's axes are a rotation");
        expect(std::fabs(DotProduct(card.centre - screen, card.y) - (kBodyTop + kCardGap + 2.0f)) < 0.001f, true,
               "the card starts just past the top of the tablet's body");
        expect(std::fabs(DotProduct(card.centre - screen, card.x)) < 0.001f, true,
               "the card is centred over the screen");
    }
    // The hold turns the screen's top 30 degrees down from the controller's raw forward, as the gun's aim.
    expect(tiltedForward.y < -0.4f && tiltedForward.z < -0.8f, true, "a -30 degree hold tilts the top downward");

    // One button starts and stops each, by the script's own state; the turn stick stays Portal 2's.
    const GameProfile::Profile &twtm = GameProfile::kThinkingWithTimeMachine;
    expect(std::string_view(twtm.offHand.press) ==
               "ent_fire @tm RunScriptCode \"if(recording){Stop()}else{StartR()}\"" && !twtm.offHand.release,
           true, "the off-hand trigger starts and stops a recording");
    expect(std::string_view(twtm.extraButton) ==
               "ent_fire @tm RunScriptCode \"if(play>0&&play<4){Stop()}else{StartP()}\"",
           true, "left X starts and stops the replay");
    expect(std::string_view(twtm.stickDown) == "invnext" && std::string_view(twtm.stickUp) == "invprev", true,
           "the turn stick keeps Portal 2's commands in Time Machine");
    expect(std::string_view(twtm.offHand.press).find(';') == std::string_view::npos &&
               std::string_view(twtm.extraButton).find(';') == std::string_view::npos,
           true, "the toggles are one console command each");

    expect(GameProfile::kThinkingWithTimeMachine.heldTablet == &kTimeMachine &&
               !GameProfile::kPortal2.heldTablet && !GameProfile::kAliveAndKicking.heldTablet &&
               !GameProfile::kPortalStoriesMel.heldTablet && !GameProfile::kPortalReloaded.heldTablet,
           true, "only Thinking with Time Machine hands the player a tablet");
}

static void TestClientNetvars()
{
    using namespace ClientNetvars;
    // DT_DynamicProp -> baseclass DT_BaseAnimating (m_nSequence, a float) -> baseclass DT_BaseEntity.
    RecvProp entityProps[2]{};
    entityProps[0].name = "m_flSimulationTime";
    entityProps[0].type = 1;
    entityProps[0].offset = 0x68;
    entityProps[1].name = "m_nModelIndex";
    entityProps[1].type = kInt;
    entityProps[1].offset = 0x350;
    RecvTable entity{entityProps, 2, nullptr, "DT_BaseEntity", true, true};
    RecvProp animatingProps[3]{};
    animatingProps[0].name = "baseclass";
    animatingProps[0].type = kDataTable;
    animatingProps[0].dataTable = &entity;
    animatingProps[1].name = "m_flPlaybackRate";
    animatingProps[1].type = 1;
    animatingProps[1].offset = 0xCF0;
    animatingProps[2].name = "m_nSequence";
    animatingProps[2].type = kInt;
    animatingProps[2].offset = 0xCF4;
    RecvTable animating{animatingProps, 3, nullptr, "DT_BaseAnimating", true, true};
    RecvProp dynamicProps[1]{};
    dynamicProps[0].name = "baseclass";
    dynamicProps[0].type = kDataTable;
    dynamicProps[0].dataTable = &animating;
    RecvTable dynamic{dynamicProps, 1, nullptr, "DT_DynamicProp", true, true};
    RecvTable world{nullptr, 0, nullptr, "DT_World", true, true};
    ClientClass dynamicClass{nullptr, nullptr, "CDynamicProp", &dynamic, nullptr, 2};
    ClientClass worldClass{nullptr, nullptr, "CWorld", &world, &dynamicClass, 1};

    expectInt(IntOffset(&worldClass, "DT_BaseAnimating", "m_nSequence"), 0xCF4,
              "m_nSequence is read from a nested table of a later class");
    expectInt(IntOffset(&worldClass, "DT_BaseEntity", "m_nModelIndex"), 0x350,
              "m_nModelIndex is read two tables down");
    expectInt(IntOffset(&worldClass, "DT_BaseAnimating", "m_flPlaybackRate"), -1, "a float prop is not an int field");
    expectInt(IntOffset(&worldClass, "DT_BaseAnimating", "m_nSkin"), -1, "a missing prop has no offset");
    expectInt(IntOffset(&worldClass, "DT_BaseFlex", "m_nSequence"), -1, "a missing table has no offset");
    expectInt(IntOffset(nullptr, "DT_BaseAnimating", "m_nSequence"), -1, "no class list, no offset");
    animatingProps[2].offset = 0x40000;
    expectInt(IntOffset(&worldClass, "DT_BaseAnimating", "m_nSequence"), -1, "an implausible offset is refused");
    dynamicClass.table = &world;
    expectInt(IntOffset(&worldClass, "DT_BaseEntity", "m_nModelIndex"), -1, "unreachable tables are not found");
}

static void TestStereoRandomReplay()
{
    using Eye = StereoRandomReplay::Eye;
    StereoRandomReplay replay;
    float next = 0.0f;
    auto fresh = [&] { return next += 1.0f; };
    int streamA = 0, streamB = 0, siteOne = 0, siteTwo = 0;
    const auto a1 = StereoRandomReplay::Caller(&streamA, &siteOne);
    const auto a2 = StereoRandomReplay::Caller(&streamA, &siteTwo);
    const auto b1 = StereoRandomReplay::Caller(&streamB, &siteOne);

    expectNear(replay.Draw(a1, fresh), 1.0f, "outside an eye every draw is fresh");
    replay.BeginEye(Eye::Left);
    expectNear(replay.Draw(a1, fresh), 2.0f, "left eye draws fresh");
    expectNear(replay.Draw(b1, fresh), 3.0f, "left eye, other stream");
    expectNear(replay.Draw(a1, fresh), 4.0f, "left eye, same caller again");
    expectNear(replay.Draw(a2, fresh), 5.0f, "left eye, same stream from another site");
    replay.EndEye();
    expectNear(replay.Draw(a1, fresh), 6.0f, "between the eyes draws stay fresh");
    replay.BeginEye(Eye::Right);
    expectNear(replay.Draw(b1, fresh), 3.0f, "right eye gets the other stream's left value despite the order");
    expectNear(replay.Draw(a1, fresh), 2.0f, "right eye gets the caller's first left value");
    expectNear(replay.Draw(a2, fresh), 5.0f, "right eye keeps callers apart by site");
    expectNear(replay.Draw(a1, fresh), 4.0f, "right eye gets the caller's second left value");
    expectNear(replay.Draw(a1, fresh), 7.0f, "a draw the left eye never made is fresh");
    expectNear(replay.Draw(StereoRandomReplay::Caller(&siteTwo, &siteOne), fresh), 8.0f,
               "an unknown caller is fresh");
    replay.EndEye();
    const auto counts = replay.TakeCounts();
    expectInt(static_cast<int>(counts.recorded), 4, "left draws counted");
    expectInt(static_cast<int>(counts.replayed), 4, "replayed draws counted");
    expectInt(static_cast<int>(counts.fresh), 2, "fresh right draws counted");
    expectInt(static_cast<int>(replay.TakeCounts().recorded), 0, "counts reset once taken");

    replay.BeginEye(Eye::Left);
    expectNear(replay.Draw(a1, fresh), 9.0f, "next frame's left eye draws fresh again");
    replay.EndEye();
    replay.BeginEye(Eye::Right);
    expectNear(replay.Draw(a1, fresh), 9.0f, "next frame replays only that frame's left values");
    expectNear(replay.Draw(b1, fresh), 10.0f, "a caller silent in this left eye is fresh");
    replay.EndEye();
}

static void TestPerfStats()
{
    std::vector<float> samples;
    for (int i = 1; i <= 100; ++i) samples.push_back(static_cast<float>(i));
    const auto summary = PerfStats::Summarize(samples);
    expectInt(static_cast<int>(summary.count), 100, "perf summary counts every sample");
    expectNear(summary.average, 50.5f, "perf summary averages samples");
    expectNear(summary.p95, 95.0f, "perf p95 is the 95th of 100 sorted samples");
    expectNear(summary.maximum, 100.0f, "perf summary keeps the maximum");
    expectNear(PerfStats::Summarize({7.0f}).p95, 7.0f, "single sample is its own p95");
    expectInt(static_cast<int>(PerfStats::Summarize({}).count), 0, "empty window summarises to nothing");

    expectNear(static_cast<float>(PerfStats::MainWorkMs(22.2, 9.0, 4.0)), 9.2f,
               "main work is the frame minus GPU drain and pose wait");
    expectNear(static_cast<float>(PerfStats::MainWorkMs(10.0, 8.0, 4.0)), 0.0f,
               "main work never goes negative when waits overlap the boundary");

    const std::uint64_t mib = 1ull << 20, space = 4095 * mib;
    PerfStats::AddressSpaceWatch addressSpace;
    expect(addressSpace.Observe(space, space - 2826 * mib), false, "address space at 69% stays quiet");
    expect(addressSpace.Observe(space, space - 3300 * mib), true, "address space past 80% warns");
    expect(addressSpace.Observe(space, space - 3400 * mib), false, "address space warns once while high");
    expect(addressSpace.Observe(space, space - 3150 * mib), false, "address space above the re-arm share stays quiet");
    expect(addressSpace.Observe(space, space - 3000 * mib), false, "address space below the re-arm share re-arms silently");
    expect(addressSpace.Observe(space, space - 3300 * mib), true, "address space warns again after re-arming");
    expect(PerfStats::AddressSpaceWatch().Observe(0, 0), false, "address space ignores an empty reading");
    expect(PerfStats::AddressSpaceWatch().Observe(space, space + 1), false, "address space ignores an impossible reading");

    expectText(Logger::RotatedPath("C:\\game\\bin\\portal2vr_perf.log"), "C:\\game\\bin\\portal2vr_perf.old.log",
               "rotated log keeps its folder and extension");
    expectText(Logger::RotatedPath("C:\\game.dir\\log"), "C:\\game.dir\\log.old",
               "rotated log without an extension ignores dots in the folder");
    expect(Logger::ShouldRotate(Logger::kRotateBytes - 1), false, "log under the limit is kept");
    expect(Logger::ShouldRotate(Logger::kRotateBytes), true, "log at the limit rotates");

    PerfStats::Window window;
    window.Add(PerfStats::Metric::Frame, 11.0);
    window.Add(PerfStats::Metric::Frame, std::numeric_limits<double>::quiet_NaN());
    window.Add(PerfStats::Metric::Frame, -1.0);
    expectInt(static_cast<int>(window.Get(PerfStats::Metric::Frame).count), 1,
              "invalid perf samples are dropped");
    expectText(PerfStats::FormatMetrics(window), " frame=11.00/11.00/11.00",
               "perf line lists only metrics with samples");
    window.Clear();
    expectText(PerfStats::FormatMetrics(window), "", "cleared perf window prints nothing");

    const PerfStats::CompositorCounts start{100, 5, 10, 0};
    const auto delta = PerfStats::CountsSince(start, {190, 6, 25, 1});
    expectInt(static_cast<int>(delta.presents), 90, "compositor presents are reported per window");
    expectInt(static_cast<int>(delta.reprojected), 15, "reprojected frames are reported per window");
    const auto restarted = PerfStats::CountsSince(start, {3, 0, 0, 0});
    expectInt(static_cast<int>(restarted.presents), 0, "compositor restart reports zero, not a wrap");

    PerfStats::FrameBreakdown worst{21.3, 2.2, 0.9, 4.5, 17.4, 0.2};
    expectText(PerfStats::FormatBreakdown(worst), " worst=21.3:2.2:0.9:4.5:17.4:0.2",
               "worst frame lists frame, main, pair, drain, poses and submit");
    expectText(PerfStats::FormatBreakdown({}), "", "a window without frames has no worst frame");
    expect(PerfStats::IsLongFrame(16.0, 90.0f), false, "one refresh plus jitter is not a long frame at 90 Hz");
    expect(PerfStats::IsLongFrame(17.0, 90.0f), true, "a frame over 1.5 refreshes at 90 Hz is long");
    expect(PerfStats::IsLongFrame(13.0, 120.0f), true, "the long threshold follows the refresh rate");
    expect(PerfStats::IsLongFrame(500.0, 0.0f), false, "unknown refresh rate never counts long frames");

    PerfStats::CompilerActivity compiler;
    expectText(compiler.Format(0), "", "no compiler counters means no compiler fields");
    expect(compiler.Note({10, 10, 50, 7}), false, "an idle compiler leaves the frame unmarked");
    expect(compiler.Note({10, 14, 52, 7}), true, "queued compiles mark the frame busy");
    expect(compiler.Note({14, 14, 53, 9}), true, "compiles finished since the last Present mark the frame busy");
    expect(compiler.Note({14, 14, 53, 9}), false, "the compiler goes idle again");
    expect(compiler.Note({15, 14, 53, 9}), true, "done overtaking total between reads is not negative work");
    expectText(compiler.Format(2), " compiled=5 queued=4 busy=3 longBusy=2 pipes=3 libs=2",
               "compiler fields report the window's deltas, peak queue and busy frames");
    compiler.StartWindow();
    expectText(compiler.Format(0), " compiled=0 queued=0 busy=0 longBusy=0 pipes=0 libs=0",
               "a new window starts from the last counters");
    compiler.Clear();
    expectText(compiler.Format(0), "", "a reset compiler window prints nothing");
    expectText(PerfStats::FormatAddressSpace(4ull << 30, 1ull << 30), " vm=3072 vmMax=4096",
               "address space reports used and total MiB");
    expectText(PerfStats::FormatAddressSpace(0, 0), "", "unknown address space prints nothing");

    PerfStats::AbSchedule ab;
    expect(ab.SideB(), false, "the A/B test starts on side A");
    expect(ab.Next(2), false, "the side holds for the configured number of windows");
    expect(ab.Next(2), true, "the side changes after the configured windows");
    expect(ab.SideB(), true, "the A/B test moves to side B");
    ab.Next(2);
    expect(ab.Next(2), true, "the side changes back");
    expect(ab.SideB(), false, "the A/B test returns to side A");
    expect(ab.Next(1), true, "one window per side swaps every window");

    expect(ConfigSnapshot{}.explicitTiming, true, "explicit timing is on without any config entry");
    expectInt(ConfigSnapshot{}.perfAbSeconds, 0, "the A/B test is off without any config entry");
    std::istringstream abConfig("ExplicitTiming=false\nPerfAbSeconds=30 # swap\n"
                                "PerfAbCommandA=cl_threaded_bone_setup 0;r_threaded_shadow_clip 0\n"
                                "PerfAbCommandB=cl_threaded_bone_setup 1 # on\n");
    const auto parsedAb = ParseConfig(abConfig, ConfigSnapshot{});
    expect(parsedAb.value.explicitTiming, false, "ExplicitTiming=false restores implicit timing");
    expectInt(parsedAb.value.perfAbSeconds, 30, "the A/B period is configurable");
    expectText(parsedAb.value.perfAbCommandA, "cl_threaded_bone_setup 0;r_threaded_shadow_clip 0",
               "A/B commands keep spaces and separators");
    expectText(parsedAb.value.perfAbCommandB, "cl_threaded_bone_setup 1", "A/B commands drop trailing comments");

    expect(ConfigSnapshot{}.perfLog, true, "perf log is on without any config entry");
    std::istringstream perfConfig("PerfLog=false\nPerfLogIntervalSeconds=10\n");
    const auto parsedPerf = ParseConfig(perfConfig, ConfigSnapshot{});
    expect(parsedPerf.value.perfLog, false, "PerfLog=false turns the perf log off");
    expectInt(parsedPerf.value.perfLogIntervalSeconds, 10, "perf log interval is configurable");
    expect(ConfigSnapshot{}.gpuDrainEachFrame, false, "stereo frames skip the per-frame GPU drain by default");
    std::istringstream drainConfig("GpuDrainEachFrame=true\n");
    expect(ParseConfig(drainConfig, ConfigSnapshot{}).value.gpuDrainEachFrame, true,
           "GpuDrainEachFrame=true restores the per-frame drain");
    std::istringstream badInterval("PerfLogIntervalSeconds=0\n");
    expectInt(ParseConfig(badInterval, ConfigSnapshot{}).value.perfLogIntervalSeconds, 5,
              "out-of-range perf interval keeps the previous value");
}

static const VrSettings::Item &MenuItem(const char *key)
{
    for (const auto &page : VrSettings::Pages())
        for (const auto &item : page.items)
            if (item.key && std::strcmp(item.key, key) == 0) return item;
    std::cerr << "menu item " << key << " missing\n";
    std::abort();
}

static void TestVrOptions()
{
    using namespace VrSettings;
    const std::uint8_t code[] = {0x55, 0x8B, 0xEC, 0x8B, 0x0D, 0x78, 0x74, 0x15, 0x10};
    expect(Portal2Vgui::MatchesSignature(code, "55 8B EC 8B 0D ? ? ? 10"), true,
           "VGUI signature wildcards skip relocated absolute addresses");
    expect(Portal2Vgui::MatchesSignature(code, "55 8B EC 8B 0D ?? ?? ?? 11"), false,
           "VGUI signature rejects a different fixed byte");
    expect(Portal2Vgui::MatchesSignature(code, ""), false, "empty VGUI signature never matches");
    expectInt(static_cast<int>(Portal2Vgui::SignatureLength("55 ? ?? 8B")), 4,
              "VGUI signature length counts wildcard bytes");

    // client.dll 0x102F82F0, CBaseModFrame::DrawDialogBackground marking a tile.
    const std::uint8_t site[] = {0x6A, 0x00, 0x51, 0x8B, 0x4D, 0xEC, 0x50, 0x8D, 0x14, 0x0B, 0x52,
        0xE8, 0xF0, 0x0E, 0x00, 0x00, 0x8B, 0xC8, 0xE8, 0x19, 0x2B, 0x00, 0x00, 0x8B, 0xC8,
        0xE8, 0xE2, 0xFC, 0x00, 0x00, 0x80, 0xBE, 0x00, 0x07, 0x00, 0x00, 0x00};
    expect(Portal2Vgui::MatchesSignature(site, Portal2Transition::kCallSiteSignature), true,
           "transition call-site signature matches the observed DrawDialogBackground bytes");
    expectInt(static_cast<int>(Portal2Vgui::SignatureLength(Portal2Transition::kCallSiteSignature)),
              static_cast<int>(sizeof(site)), "transition call-site signature covers the observed bytes");
    const auto callTarget = [&](std::size_t offset) {
        std::int32_t displacement = 0;
        std::memcpy(&displacement, site + offset + 1, sizeof(displacement));
        return 0x102F82F0u + static_cast<std::uint32_t>(offset) + 5u + static_cast<std::uint32_t>(displacement);
    };
    expectInt(static_cast<int>(callTarget(Portal2Transition::kSingletonCall)), 0x102F91F0,
              "first call is CBaseModPanel::GetSingleton");
    expectInt(static_cast<int>(callTarget(Portal2Transition::kPanelCall)), 0x102FAE20,
              "second call is GetTransitionEffectPanel");
    expectInt(static_cast<int>(callTarget(Portal2Transition::kMarkCall)), 0x10307FF0,
              "third call is MarkTileAt");
    // GetTransitionEffectPanel: add ecx,<handle>; jmp PHandle::Get (Portal 2 +0x460, AAK +0x45C).
    const std::uint8_t portal2Panel[] = {0x81, 0xC1, 0x60, 0x04, 0x00, 0x00, 0xE9};
    const std::uint8_t aakPanel[] = {0x81, 0xC1, 0x5C, 0x04, 0x00, 0x00, 0xE9};
    const std::uint8_t otherPanel[] = {0x81, 0xC1, 0x5C, 0x05, 0x00, 0x00, 0xE9};
    expect(Portal2Vgui::MatchesSignature(portal2Panel, Portal2Transition::kGetPanelSignature) &&
               Portal2Vgui::MatchesSignature(aakPanel, Portal2Transition::kGetPanelSignature),
           true, "transition panel accessor matches both builds");
    expect(Portal2Vgui::MatchesSignature(otherPanel, Portal2Transition::kGetPanelSignature), false,
           "transition panel accessor rejects a handle outside the BaseModPanel range");

    // Options > VR colours from basemodui_scheme (values from both games' .res files).
    using VrMenuPalette::Colour;
    const auto palette = [](const std::map<std::string, Colour> &scheme) {
        return VrMenuPalette::FromScheme([&](const char *name, Colour fallback) {
            const auto found = scheme.find(name);
            return found == scheme.end() ? fallback : found->second;
        });
    };
    const auto same = [](const VrMenuPalette::Palette &a, const VrMenuPalette::Palette &b) {
        return a.text == b.text && a.focusText == b.focusText && a.disabledText == b.disabledText &&
               a.cursor == b.cursor && a.arrowActive == b.arrowActive && a.arrowInactive == b.arrowInactive &&
               a.title == b.title && a.footerText == b.footerText && a.footerHotText == b.footerHotText;
    };
    const Colour white{255, 255, 255, 255};
    const std::map<std::string, Colour> portal2Scheme{
        {"HybridButton.TextColor", {0, 0, 0, 255}}, {"HybridButton.FocusColor", {240, 240, 240, 255}},
        {"HybridButton.DisabledColor", {140, 140, 140, 255}}, {"HybridButton.CursorColor", {0, 0, 0, 240}},
        {"HybridButton.ListButtonActiveColor", white}, {"HybridButton.ListButtonInactiveColor", {255, 255, 255, 60}},
        {"Dialog.TitleColor", {0, 0, 0, 255}}, {"FooterPanel.TextColor", {100, 100, 100, 255}}};
    expect(same(palette(portal2Scheme), VrMenuPalette::kPortal2), true, "Portal 2's scheme keeps the matched palette");
    expect(same(palette({}), VrMenuPalette::kPortal2), true, "an unreadable scheme keeps Portal 2's palette");
    auto aakScheme = portal2Scheme;
    aakScheme["HybridButton.TextColor"] = white;
    aakScheme["HybridButton.CursorColor"] = {45, 125, 157, 240};
    aakScheme["Dialog.TitleColor"] = white;
    aakScheme["FooterPanel.TextColor"] = white;
    const auto aak = palette(aakScheme);
    expect(aak.text == white && aak.title == white && aak.footerText == white, true,
           "Alive & Kicking's scheme gives white text, title and footer");
    expect(aak.cursor == Colour{45, 125, 157, 240}, true, "Alive & Kicking's blue cursor is drawn as the scheme gives it");
    expect(aak.footerHotText == VrMenuPalette::kBlack, true, "light footer text turns black on the light hover texture");
    expect(aak.focusText == VrMenuPalette::kPortal2.focusText && aak.disabledText == VrMenuPalette::kPortal2.disabledText,
           true, "colours both schemes share stay Portal 2's");
    auto darkFooter = portal2Scheme;
    darkFooter["FooterPanel.TextColor"] = {20, 20, 20, 255};
    expect(palette(darkFooter).footerHotText == Colour{20, 20, 20, 255}, true, "dark footer text keeps its colour on hover");
    const std::uint8_t getColor[] = {0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x83, 0xEC, 0x0C, 0x50, 0xE8};
    expect(Portal2Vgui::MatchesSignature(getColor, Portal2Vgui::SchemeSlot::GetColor.signature), true,
           "CScheme::GetColor prologue");

    // CModelInfoClient slots as read from Portal 2's engine.dll (Alive & Kicking's differ only in
    // the relocated words).
    const std::uint8_t getModel[] = {0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x50, 0xE8, 0xC4, 0x91, 0xEE, 0xFF,
                                     0x8B, 0xC8, 0xE8, 0x1D, 0x6D, 0xEF, 0xFF, 0x5D, 0xC2, 0x04, 0x00};
    const std::uint8_t getStudiomodel[] = {0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x83, 0xB8, 0x10, 0x01, 0x00, 0x00,
        0x03, 0x75, 0x19, 0x8B, 0x0D, 0xF8, 0xFC, 0x6C, 0x10, 0x0F, 0xB7, 0x80, 0x38, 0x01, 0x00, 0x00, 0x8B, 0x11,
        0x8B, 0x52, 0x34, 0x50, 0xFF, 0xD2, 0x5D, 0xC2, 0x04, 0x00, 0x33, 0xC0, 0x5D, 0xC2, 0x04, 0x00};
    expect(Portal2Vgui::MatchesSignature(getModel, ModelInfoAbi::GetModel.signature) &&
           Portal2Vgui::MatchesSignature(getModel, ModelInfoAbi::GetModelIndex.signature) &&
           Portal2Vgui::MatchesSignature(getStudiomodel, ModelInfoAbi::GetStudiomodel.signature), true,
           "IVModelInfo GetModel, GetModelIndex and GetStudiomodel prologues");
    expect(Portal2Vgui::MatchesSignature(getModel, ModelInfoAbi::GetStudiomodel.signature), false,
           "a forwarding stub is not taken for GetStudiomodel");
    const std::int32_t studioHeader[] = {ModelInfoAbi::kStudioId, 49, -1964506577};
    const std::int32_t notStudio[] = {0x50534449, 49, -1964506577};
    std::int32_t checksum = 0;
    expect(ModelInfoAbi::ReadChecksum(studioHeader, checksum) && checksum == -1964506577, true,
           "the studio checksum follows the IDST id and version");
    expect(ModelInfoAbi::ReadChecksum(notStudio, checksum) || ModelInfoAbi::ReadChecksum(nullptr, checksum), false,
           "anything that is not a studio header is ignored");

    ConfigSnapshot config;
    expect(Step(MenuItem("SnapTurning"), config, 1) == std::optional<std::string>("true"), true,
           "snap turning toggles on");
    expect(Step(MenuItem("SnapTurnAngle"), config, 1).has_value(), false,
           "snap angle is inert while snap turning is off");
    config.snapTurning = true;
    expect(Step(MenuItem("SnapTurnAngle"), config, 1) == std::optional<std::string>("60"), true,
           "snap angle steps up the preset ladder");
    expect(Step(MenuItem("SnapTurnAngle"), config, -1) == std::optional<std::string>("30"), true,
           "snap angle steps down the preset ladder");
    config.snapTurnAngle = 22.5f;
    expect(Step(MenuItem("SnapTurnAngle"), config, 1) == std::optional<std::string>("30"), true,
           "off-ladder snap angle snaps to the next preset");
    config.snapTurnAngle = 90.0f;
    expect(Step(MenuItem("SnapTurnAngle"), config, 1).has_value(), false, "snap angle stops at 90");
    expect(Step(MenuItem("TurnSpeed"), config, 1).has_value(), false,
           "smooth turn speed is inert while snap turning is on");
    config.snapTurning = false;
    expect(Step(MenuItem("TurnSpeed"), config, 1) == std::optional<std::string>("0.2"), true,
           "smooth turn speed steps on its grid");
    config.turnSpeed = 0.12f;
    expect(Step(MenuItem("TurnSpeed"), config, 1) == std::optional<std::string>("0.15"), true,
           "off-grid turn speed snaps up");
    expect(Step(MenuItem("TurnSpeed"), config, -1) == std::optional<std::string>("0.1"), true,
           "off-grid turn speed snaps down");
    config.turnSpeed = 1.0f;
    expect(Step(MenuItem("TurnSpeed"), config, 1).has_value(), false, "turn speed stops at the menu maximum");
    config.vrScale = 100.0f;
    expect(Step(MenuItem("VRScale"), config, 1).has_value(), false,
           "a config value above the menu range never steps down when increasing");
    expect(Step(MenuItem("MovementDirection"), config, 1) == std::optional<std::string>("LeftController"), true,
           "movement direction cycles forward");
    expect(Step(MenuItem("MovementDirection"), config, -1) == std::optional<std::string>("RightController"), true,
           "movement direction wraps backward like a list button");
    config.roomscaleMode = RoomscaleMotion::Mode::ActiveExperimental;
    expect(Enabled(MenuItem("6DOF"), config), false, "positional tracking is locked by active roomscale");
    config.roomscaleMode = RoomscaleMotion::Mode::Off;

    expectText(DisplayValue(MenuItem("SnapTurning"), config), "Disabled", "toggle uses Portal 2 wording");
    expectText(DisplayValue(MenuItem("MovementDirection"), config), "Head", "choice shows its label");
    config.hapticsIntensity = 0.8f;
    expectText(DisplayValue(MenuItem("HapticsIntensity"), config), "80%", "vibration strength is a percentage");
    expectText(DisplayValue(MenuItem("SnapTurnAngle"), config), "90\xC2\xB0", "snap angle shows degrees");
    config.heightOffsetMeters = 0.05f;
    expectText(DisplayValue(MenuItem("HeightOffsetMeters"), config), "+0.05 m", "height offset is signed");
    config.heightOffsetMeters = 0.0f;
    expectText(DisplayValue(MenuItem("HeightOffsetMeters"), config), "0.00 m", "zero height offset is unsigned");
    expectText(DisplayValue(MenuItem("IPDScale"), config), "1.00x", "IPD scale is a multiplier");
    expectText(DisplayValue(MenuItem("RenderWindow"), config), "Disabled", "desktop mirror uses list labels");

    std::istringstream overridesFile("# comment\nSnapTurning=true # inline\nRoomscaleMode=ActiveExperimental\n"
                                     "TurnSpeed = 0.3\nBogus=1\nHaptics=\n");
    const auto overrides = ParseOverrides(overridesFile);
    expectInt(static_cast<int>(overrides.size()), 2, "overrides keep only menu keys with values");
    expect(overrides.count("RoomscaleMode") == 0, true, "restart-only keys never come from the in-game file");
    std::istringstream roundTrip(SerializeOverrides(overrides));
    expect(ParseOverrides(roundTrip) == overrides, true, "overrides file round-trips");
    std::istringstream layered(ComposeConfigText("SnapTurning=false\nTurnSpeed=0.15\nVRScale=40\n", overrides));
    const auto layeredConfig = ParseConfig(layered, ConfigSnapshot{});
    expect(layeredConfig.value.snapTurning, true, "in-game override wins over config.txt");
    expectNear(layeredConfig.value.turnSpeed, 0.3f, "in-game number override wins over config.txt");
    expectNear(layeredConfig.value.vrScale, 40.0f, "config.txt keys without overrides still apply");
    expect(layeredConfig.errors.empty(), true, "layered config parses cleanly");

    ConfigSnapshot active;
    active.roomscaleMode = RoomscaleMotion::Mode::ActiveExperimental;
    std::istringstream rejected(ComposeConfigText("RoomscaleMode=ActiveExperimental\n6DOF=true\n", {{"6DOF", "false"}}));
    const auto rejectedConfig = ApplyRuntimeConfig(active, ParseConfig(rejected, active), true);
    expect(rejectedConfig.value.sixDof, true, "dependent override rejection keeps the active value");

    expectInt(TallTiles(7), 4, "seven rows fit the native four-tile Video dialog");
    expectInt(TallTiles(9), 5, "main VR page is five tiles tall");
    expectInt(TallTiles(10), 6, "advanced VR page is six tiles tall");
    // Native Video dialog measured at 2560x1440 (3 px per unit): body 300,615 1050x600,
    // first cursor bar at y=683 (75 px), Back button 146x45 at 300,1251.
    const auto video = LayoutPage(3.0f, 300, 1215, 7, 120, {86, 199}, 45);
    expectInt(video.body.y, 615, "Video body top");
    expectInt(video.body.w, 1050, "Video body width is seven tiles");
    expectInt(video.tab.y, 465, "title tab sits one tile above the body");
    expectInt(video.tab.w, 300, "short titles use a two-tile tab");
    expectInt(video.rows[0].x, 303, "rows inset one unit from the body");
    expectInt(video.rows[0].w, 1044, "rows span the body minus two units");
    const auto bar = CursorBar(video.rows[0], 3.0f);
    expectInt(bar.y, 683, "cursor bar top matches the native dialog");
    expectInt(bar.h, 75, "cursor bar is 25 units tall");
    expectInt(video.footer[0].y, 1251, "footer sits 12 units below the body");
    expectInt(video.footer[0].w, 146, "footer width is text plus 20 units");
    expectInt(video.footer[1].x, 482, "footer buttons are 12 units apart");
    expectInt(LayoutPage(3.0f, 300, 1215, 7, 350, {}, 45).tab.w, 450, "long titles widen the tab by tiles");
    expectInt(EntryRect({303, 600, 744, 60}, 75).y, 675, "VR entry sits one row pitch below CONTROLLER");

    HitAreas areas;
    areas.layout = video;
    areas.unit = 3.0f;
    areas.arrowRow = 0;
    areas.decrease = {1000, 683, 60, 75};
    areas.increase = {1270, 683, 60, 75};
    expect(HitTest(areas, 1010, 700).type == TargetType::Decrease, true, "left arrow hit");
    expect(HitTest(areas, 1280, 700).type == TargetType::Increase, true, "right arrow hit");
    const auto row = HitTest(areas, 500, 770);
    expect(row.type == TargetType::Row && row.index == 1, true, "row hit uses the cursor bar band");
    const auto footer = HitTest(areas, 520, 1270);
    expect(footer.type == TargetType::Footer && footer.index == 1, true, "footer button hit");
    expect(HitTest(areas, 320, 1211).type == TargetType::Body, true, "empty dialog area is still the dialog");
    expect(HitTest(areas, 10, 10).type == TargetType::None, true, "outside the dialog");

    auto focus = MoveFocus({false, 8}, 9, 2, 1);
    expect(focus.footer && focus.index == 0, true, "down from the last row reaches the footer");
    focus = MoveFocus(focus, 9, 2, 1);
    expect(!focus.footer && focus.index == 0, true, "down from the footer wraps to the first row");
    focus = MoveFocus(focus, 9, 2, -1);
    expect(focus.footer && focus.index == 0, true, "up from the first row reaches the footer");
    focus = MoveFocus(focus, 9, 2, -1);
    expect(!focus.footer && focus.index == 8, true, "up from the footer returns to the last row");
    expectInt(MoveFooterFocus({true, 1}, 2, 1).index, 1, "footer focus clamps at the last button");
}

// A fake client.dll data section: datamap entries {type, name pointer, offset} and their names.
struct FakeDatamap
{
    static constexpr std::uintptr_t kAddress = 0x10000000;
    std::vector<unsigned char> bytes = std::vector<unsigned char>(1024, 0);
    std::size_t nextName = 8, nextEntry = 512;

    std::uint32_t Name(const char *name)
    {
        const std::size_t at = nextName;
        std::memcpy(bytes.data() + at, name, std::strlen(name) + 1);
        nextName += std::strlen(name) + 2;
        return static_cast<std::uint32_t>(kAddress + at);
    }
    void Entry(std::uint32_t type, std::uint32_t name, std::uint32_t offset)
    {
        const std::uint32_t words[] = {type, name, offset};
        std::memcpy(bytes.data() + nextEntry, words, sizeof(words));
        nextEntry += 16;
    }
    std::vector<PortalDiagnostics::Section> Sections() const { return {{bytes.data(), bytes.size(), kAddress}}; }
};

// Plays one stereo frame against ShadowDepthReuse::Pair the way the hooks do, counting the
// shadow manager's pushes (each original compute) and pops (each original unlock).
struct ShadowFrame {
    ShadowDepthReuse::Pair &pair;
    int pushes = 0, pops = 0, computes = 0, widened = 0;
    void Compute(int eye, bool wanted, bool same)
    {
        const auto action = pair.Compute(eye, wanted, same);
        if (ShadowDepthReuse::NeedsClose(action)) ++pops;
        if (action == ShadowDepthReuse::ComputeAction::Skip) return;
        ++pushes;
        ++computes;
        if (action == ShadowDepthReuse::ComputeAction::Widened ||
            action == ShadowDepthReuse::ComputeAction::CloseThenWidened) ++widened;
    }
    void Unlock(int eye)
    {
        if (pair.Unlock(eye) == ShadowDepthReuse::UnlockAction::Original) ++pops;
    }
    void Finish()
    {
        if (pair.Finish()) ++pops;
    }
};

static void TestShadowDepthReuse()
{
    using namespace ShadowDepthReuse;
    {
        Pair pair;
        ShadowFrame frame{pair};
        frame.Compute(1, true, false);
        expect(pair.Unlock(1) == UnlockAction::Hold, true, "the left eye's unlock waits for the right eye");
        frame.Compute(2, true, true);
        frame.Unlock(2);
        frame.Finish();
        expectInt(frame.computes, 1, "reuse renders the shadow maps once per stereo frame");
        expectInt(frame.widened, 1, "the left eye culls with the widened view");
        expectInt(frame.pushes, frame.pops, "reuse keeps the flashlight state push and pop balanced");
        expect(pair.Open(), false, "the pair is closed after the right eye");
    }
    {
        Pair pair;
        ShadowFrame frame{pair};
        frame.Compute(1, false, false);
        frame.Unlock(1);
        frame.Compute(2, false, true);
        frame.Unlock(2);
        frame.Finish();
        expectInt(frame.computes, 2, "reuse off renders the maps for each eye");
        expectInt(frame.widened, 0, "reuse off leaves the left eye's view alone");
        expectInt(frame.pushes, frame.pops, "reuse off stays balanced");
    }
    {
        Pair pair;
        ShadowFrame frame{pair};
        frame.Compute(1, true, false);
        frame.Unlock(1);
        frame.Compute(2, true, false); // a portal between the eyes
        frame.Unlock(2);
        frame.Finish();
        expectInt(frame.computes, 2, "eyes on two sides of a portal render their own maps");
        expectInt(frame.pushes, frame.pops, "a split frame releases the left eye's maps first");
    }
    {
        Pair pair;
        ShadowFrame frame{pair};
        frame.Compute(1, true, false);
        frame.Unlock(1);
        frame.Finish(); // the right eye never reached its scene
        expectInt(frame.pushes, frame.pops, "a missing right eye still pops the left eye's push");
        frame.Compute(0, true, true); // binocular zoom view after the pair
        frame.Unlock(0);
        expectInt(frame.computes, 2, "other views render their own maps");
        expectInt(frame.pushes, frame.pops, "other views stay balanced");
    }
    {
        Pair pair;
        ShadowFrame frame{pair};
        frame.Compute(1, true, false);
        frame.Unlock(1);
        frame.Compute(2, false, true); // the A/B side flipped between the eyes
        frame.Unlock(2);
        frame.Finish();
        expectInt(frame.computes, 1, "the right eye follows the pair the left eye opened");
        expectInt(frame.pushes, frame.pops, "an A/B flip between the eyes stays balanced");
    }
    {
        Pair pair;
        ShadowFrame frame{pair};
        frame.Compute(1, true, false);
        frame.Compute(1, true, false); // a second main view inside the left eye
        frame.Unlock(1);
        frame.Compute(2, true, true);
        frame.Unlock(2);
        frame.Finish();
        expectInt(frame.pushes, frame.pops, "a repeated left-eye compute closes the first one");
        expectInt(frame.computes, 2, "the repeated left-eye compute still renders");
    }
    {
        Pair pair;
        ShadowFrame frame{pair};
        for (int i = 0; i < 3; ++i) {
            frame.Compute(1, true, false);
            frame.Unlock(1);
            frame.Compute(2, true, true);
            frame.Unlock(2);
            frame.Finish();
        }
        expectInt(frame.computes, 3, "consecutive frames render once each");
        expectInt(frame.pushes, frame.pops, "consecutive frames stay balanced");
    }
    expectNear(CullPullback(2.0f, 90.0f, 1.0f), 2.0f, "a 90 degree view moves back by the side offset");
    expectNear(CullPullback(2.0f, 90.0f, 2.0f), 4.0f, "a wide aspect uses the narrower vertical angle");
    expectNear(CullPullback(2.0f, 90.0f, 0.5f), 2.0f, "a tall aspect keeps the horizontal angle");
    expectNear(MaxSecondEyeDistance(2.72f), 4.08f, "the right eye may sit 1.5 eye separations away");
    expectNear(MaxSecondEyeDistance(0.0f), kMinSeparation, "a zero IPD still allows a small distance");
    const View left{{0, 0, 64}, {10, 179.9f, 0}};
    expect(SameViewpoint(left, View{{2.7f, 0, 64}, {10, -179.9f, 0}}, 4.0f), true,
           "yaw wraps at 180 degrees");
    expect(SameViewpoint(left, View{{5.0f, 0, 64}, {10, 179.9f, 0}}, 4.0f), false,
           "an eye beyond the distance is another viewpoint");
    expect(SameViewpoint(left, View{{0, 0, 64}, {10, 90.0f, 0}}, 4.0f), false,
           "an eye turned through a portal is another viewpoint");
    float forward[3];
    Forward(View{{0, 0, 0}, {90, 0, 0}}.angles, forward);
    expectNear(forward[2], -1.0f, "pitch 90 looks down");
    Forward(View{{0, 0, 0}, {0, 90, 0}}.angles, forward);
    expectNear(forward[1], 1.0f, "yaw 90 looks along +y");

    expect(ConfigSnapshot{}.shadowMapReuse == Mode::On, true, "shadow map reuse is on without a config entry");
    std::istringstream reuseConfig("ShadowMapReuse=AB # test\n");
    expect(ParseConfig(reuseConfig, ConfigSnapshot{}).value.shadowMapReuse == Mode::AB, true,
           "ShadowMapReuse=AB starts the A/B test");
    std::istringstream badReuse("ShadowMapReuse=Maybe\n");
    expect(ParseConfig(badReuse, ConfigSnapshot{}).errors.empty(), false, "an unknown ShadowMapReuse is an error");
}

enum class TramFloor { OnePart, ChangingParts, Unknown };

struct TramRide {
    int requests = 0;
    int ridingFrames = 0;
    float endLag = 0.0f;          // body to real head at the end
    float maximumDrift = 0.0f;    // along the track, where the head never goes
    float maximumEyeError = 0.0f; // drawn eyes to real head
};

// Ten seconds at 90 fps in a tram moving `speed` units a frame along x, with a body that obeys
// the walk requests. After a second the head takes a 26-unit (60 cm) step along y at 0.1 units a
// frame. A head slower than the deadzone is what hid the fault on 2026-11-29: the old fixture
// moved it 0.6 units a frame, so the tram's own travel never counted as external motion there.
static TramRide RideTram(float speed, TramFloor floor)
{
    RoomscaleMotion::Motor motor;
    TramRide result;
    const auto start = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1);
    Vector walked{0, 0, 0}; // the body, relative to the tram
    float head = 0.0f;
    for (int frame = 0; frame < 900; ++frame) {
        const auto now = start + std::chrono::microseconds(11111LL * frame);
        if (frame >= 90)
            head = (std::min)(26.0f, 0.1f * (frame - 90));
        const float travel = speed * frame;
        RoomscaleMotion::Ground ground;
        if (floor != TramFloor::Unknown) {
            // Mel's two floor parts face opposite ways, on one train.
            const bool second = floor == TramFloor::ChangingParts && (frame & 1);
            ground.part = second ? RoomscaleMotion::FloorPose{340, {travel + 60.0f, 8, 0}, 180.0f}
                                 : RoomscaleMotion::FloorPose{371, {travel - 60.0f, 8, 0}, 0.0f};
            ground.root = {369, {travel, 0, 0}, 0.0f};
        }
        const Vector view = motor.OnRender({travel + walked.x, walked.y, 64}, {0, head, 0},
                                           1 + frame, 1, 43.2f, now, false, ground);
        result.maximumEyeError = (std::max)(result.maximumEyeError,
            std::hypot(walked.x + view.x, walked.y + view.y - head));
        if (const auto move = motor.OnCommand(1 + frame, {1, 0, 0}, false, now)) {
            ++result.requests;
            walked.x += move->forward / 90.0f; // facing +x, so right is -y
            walked.y -= move->side / 90.0f;
        }
        result.maximumDrift = (std::max)(result.maximumDrift, std::fabs(walked.x));
    }
    result.endLag = std::fabs(head - walked.y);
    result.ridingFrames = static_cast<int>(motor.TakeSummary().ridingFrames);
    return result;
}

static void TestPortalDiagnostics()
{
    using namespace PortalDiagnostics;
    {
        FakeDatamap map;
        const auto local = map.Name("m_PortalLocal");
        const auto up = map.Name("m_vLocalUp");
        const auto stick = map.Name("m_nStickCameraState");
        map.Entry(kFieldEmbedded, local, 0x1C60);
        map.Entry(kFieldVector, up, 0x13C);
        map.Entry(kFieldInteger, stick, 0x178);
        const auto layout = FindPlayerLayout(map.Sections());
        expect(layout.Valid() && layout.localUp == 0x1C60 + 0x13C && layout.stickCamera == 0x1C60 + 0x178, true,
               "portal diagnostics read the player's local up and stick camera from the datamap");
        expect(FieldOffset(map.Sections(), "m_vLocalUp", kFieldInteger, 0x400).has_value(), false,
               "a datamap field of another type is not taken");
        expect(FieldOffset(map.Sections(), "m_PortalLocal", kFieldEmbedded, 0x1000).has_value(), false,
               "a datamap offset past the limit is not taken");
        // client.dll fills some datamaps while it loads, so one field can be listed twice in
        // memory (m_hGroundEntity is): the lookup failed on it in both games on 2026-11-30.
        map.Entry(kFieldVector, up, 0x13C);
        const auto repeated = FieldOffset(map.Sections(), "m_vLocalUp", kFieldVector, 0x400);
        expect(repeated && *repeated == 0x13C, true, "entries that agree on the offset are one field");
        map.Entry(kFieldVector, up, 0x140);
        expect(FieldOffset(map.Sections(), "m_vLocalUp", kFieldVector, 0x400).has_value(), false,
               "a field listed at two offsets is ambiguous");
        expect(FindPlayerLayout(map.Sections()).Valid(), false, "an ambiguous field disables the local-up lines");
    }
    {
        FakeDatamap map;
        const auto up = map.Name("xm_vLocalUp"); // only "m_vLocalUp" inside a longer name
        map.Entry(kFieldVector, up + 1, 0x13C);
        expect(FieldOffset(map.Sections(), "m_vLocalUp", kFieldVector, 0x400).has_value(), false,
               "a name must start after a NUL");
    }

    Snapshot level;
    level.playerOrigin = {100, 200, 0};
    level.viewOffsetZ = 64;
    level.engineEye = {100, 200, 64};
    level.localUp = Vector(0, 0, 1);
    level.stickCamera = 0;
    expect(Anomalous(level), false, "a level player on the floor is normal");
    auto onWall = level;
    onWall.localUp = Vector(1, 0, 0);
    expect(Anomalous(onWall), true, "a local up along a wall normal is reported");
    auto movedEye = level;
    movedEye.engineEye = {100, 240, 64};
    expectNear(EyeDisplacement(movedEye), 40.0f, "the engine eye's distance from origin plus view offset");
    expect(Anomalous(movedEye), true, "an engine eye far from the player is reported");
    auto rolled = level;
    rolled.engineAngles = {0, 90, 30};
    expect(Anomalous(rolled), true, "a rolled engine camera is reported");
    rolled.engineAngles = {0, 90, 355};
    expect(Anomalous(rolled), false, "a 5 degree roll written as 355 is normal");
    auto unknown = level;
    unknown.localUp.reset();
    unknown.viewOffsetZ = NAN;
    unknown.engineEye = {500, 500, 500};
    expect(Anomalous(unknown), false, "unknown fields never raise a report");
    onWall.leftEyeThroughPortal = true;
    const std::string described = Describe(onWall);
    expect(described.find("local up (1.000 0.000 0.000)") != std::string::npos &&
               described.find("stick camera 0") != std::string::npos &&
               described.find("eye 0.0 off") != std::string::npos &&
               described.find("through a portal") != std::string::npos,
           true, "a portal diagnostics line names local up, stick camera, eye offset and the portal eye");

    using namespace std::chrono_literals;
    using Line = Watch::Line;
    Watch watch;
    const auto t0 = Watch::Clock::time_point{} + 100s;
    expect(watch.Next(t0, true) == Line::None, true, "no line before any crossing or hold");
    watch.Reset();
    expectInt(watch.OnCrossing(t0), 1, "the first crossing of a level is number 1");
    expect(watch.Next(t0, false) == Line::Window, true, "a crossing logs at once");
    expect(watch.Next(t0 + 100ms, false) == Line::None, true, "window lines are a quarter second apart");
    expect(watch.Next(t0 + 250ms, true) == Line::Window, true, "the window logs on schedule, off or not");
    expect(watch.Next(t0 + 3100ms, false) == Line::None, true, "a normal state after the window is quiet");
    expect(watch.Next(t0 + 3200ms, true) == Line::None, true, "an off state waits half a second");
    expect(watch.Next(t0 + 3700ms, true) == Line::Anomaly, true, "an off state that holds is logged");
    expect(watch.Next(t0 + 4000ms, true) == Line::None, true, "a lasting off state is not logged every frame");
    expect(watch.Next(t0 + 5700ms, true) == Line::Anomaly, true, "a lasting off state is logged every two seconds");
    expect(watch.Next(t0 + 5800ms, false) == Line::Cleared, true, "the end of a logged off state is logged");
    expect(watch.Next(t0 + 5900ms, false) == Line::None, true, "clearing is logged once");
    expect(watch.Next(t0 + 6000ms, true) == Line::None, true, "a brief flicker is not logged");
    expect(watch.Next(t0 + 6100ms, false) == Line::None, true, "an unlogged flicker does not log a clear");

    Watch capped;
    auto t = t0;
    for (int i = 0; i < Watch::kWindowCrossings; ++i, t += 10s)
        capped.OnCrossing(t);
    expect(capped.Next(t - 10s, false) == Line::Window, true, "the 20th crossing still opens a window");
    capped.OnCrossing(t);
    expect(capped.Next(t, false) == Line::None, true, "crossings past 20 in a level log no window");
    int anomalyLines = 0;
    for (int i = 0; i < 200; ++i)
        anomalyLines += capped.Next(t + 1s + std::chrono::seconds(i), true) == Line::Anomaly;
    expectInt(anomalyLines, Watch::kAnomalyLines, "off-state lines stop at 30 per level");
    capped.Reset();
    expectInt(capped.Crossings(), 0, "a new level starts counting again");
}

static void TestGunAnchor()
{
    using GunAnchor::Trail;
    Trail empty;
    expect(empty.Format().empty(), true, "no gun trail line without samples");

    // Walking at 175 units/s: 1.9 units a frame at 90 fps, 4.9 at 36 fps.
    Trail walk;
    walk.Add(1.9f, 0.0f);
    walk.Add(4.9f, 0.0f);
    walk.Add(0.0f, 0.0f); // standing still: not in the moving mean
    expect(walk.Format() == " gunTrail=4.9/3.4/0.0", true, "old max, old mean while moving, new max");

    Trail portal;
    portal.Add(1800.0f, 0.0f); // a portal crossing is not trailing
    expect(portal.Format().empty(), true, "teleports are not gun trail samples");
    portal.Add(2.0f, 1800.0f);
    expect(portal.Format() == " gunTrail=2.0/2.0/-", true, "a teleported new anchor is not counted");

    Trail unposed;
    unposed.Add(3.0f, -1.0f);
    expect(unposed.Format() == " gunTrail=3.0/3.0/-", true, "no gun posed this window shows -");
    unposed.Add(std::numeric_limits<float>::quiet_NaN(), 0.5f);
    expect(unposed.Format() == " gunTrail=3.0/3.0/-", true, "a non-finite sample is dropped");
    unposed.Clear();
    expect(unposed.Format().empty(), true, "a new window starts empty");

    expectNear(GunAnchor::Distance({0, 0, 0}, {3, 4, 0}), 5.0f, "distance between eyes");

    // Aim line and ring: RenderView builds them; the end-of-frame build only fills frames
    // without a stereo render.
    GunAnchor::AimSchedule aim;
    aim.OnPresent();
    expect(aim.BuiltAtRender(), false, "before any stereo frame the end of frame builds the aim");
    aim.OnRender();
    aim.OnPresent();
    expect(aim.BuiltAtRender(), true, "a stereo frame built it: the end of that frame skips");
    expect(aim.BuiltAtRender(), true, "a portal rebuild inside the next RenderView skips too");
    aim.OnRender();
    expect(aim.BuiltAtRender(), true, "a second RenderView in one frame still skips");
    aim.OnPresent();
    aim.OnPresent(); // a menu frame: no RenderView
    expect(aim.BuiltAtRender(), false, "after a frame without stereo the end of frame builds it");
    aim.OnPresent();
    expect(aim.BuiltAtRender(), false, "menus keep the end-of-frame build");
    aim.OnRender();
    aim.OnPresent();
    expect(aim.BuiltAtRender(), true, "back in game RenderView takes over again");
}

int main()
{
    TestTimeTablet();
    TestClientNetvars();
    TestGunAnchor();
    TestVrOptions();
    TestPortalDiagnostics();
    TestShadowDepthReuse();
    TestPerfStats();
    TestStereoRandomReplay();
    MuzzleOrigin::Sample muzzle;
    expect(muzzle.Origin({200,50,60}, {0,90,0}, 1, 2, 1.0).has_value(), false,
           "missing muzzle sample cannot fall back to controller origin");
    expect(muzzle.Capture({110,18,31}, {100,20,30}, {0,0,0}, 1, 2, 1.0), true,
           "native muzzle is captured relative to actual model pose");
    const auto rebasedMuzzle = muzzle.Origin({200,50,60}, {0,90,0}, 1, 2, 1.01);
    expect(rebasedMuzzle.has_value(), true, "fresh muzzle sample follows current model pose");
    if (rebasedMuzzle) expectVectorNear(*rebasedMuzzle, {202,60,61},
           "muzzle is rotated and translated, not left at previous world position");
    expect(muzzle.Origin({200,50,60}, {0,90,0}, 3, 2, 1.01).has_value(), false,
           "another player cannot use local muzzle sample");
    expect(muzzle.Origin({200,50,60}, {0,90,0}, 1, 3, 1.01).has_value(), false,
           "changed weapon cannot use prior muzzle sample");
    expect(muzzle.Origin({200,50,60}, {0,90,0}, 1, 2, 1.3).has_value(), false,
           "stale animation sample is rejected");
    expect(muzzle.Origin({200,50,60}, {0,90,0}, 1, 2, 0.9).has_value(), false,
           "future sample is rejected");
    const float invalidMuzzleFloat = std::numeric_limits<float>::quiet_NaN();
    expect(muzzle.Origin({invalidMuzzleFloat,0,0}, {0,0,0}, 1, 2, 1.01).has_value(), false,
           "nonfinite current model origin is rejected");
    expect(muzzle.Origin({0,0,0}, {0,invalidMuzzleFloat,0}, 1, 2, 1.01).has_value(), false,
           "nonfinite current model rotation is rejected");
    expect(muzzle.Capture({invalidMuzzleFloat,0,0}, {0,0,0}, {0,0,0}, 1, 2, 1.1), false,
           "invalid native sample is rejected");
    expect(muzzle.Origin({0,0,0}, {0,0,0}, 1, 2, 1.11).has_value(), false,
           "bad capture invalidates previously valid data");
    expect(muzzle.Capture({257,0,0}, {0,0,0}, {0,0,0}, 1, 2, 1.2), false,
           "implausible attachment offset is rejected");
    expect(muzzle.Capture({1,0,0}, {0,0,0}, {0,0,0}, 0, 2, 1.2), false,
           "missing player identity is rejected");
    expect(muzzle.Capture({1,0,0}, {0,0,0}, {0,0,0}, 1, 0, 1.2), false,
           "missing weapon identity is rejected");
    expect(muzzle.Capture({1,0,0}, {0,0,0}, {0,0,0}, 1, 2, 1.2), true,
           "sample recovers after validation failure");
    muzzle.Invalidate();
    expect(muzzle.Origin({0,0,0}, {0,0,0}, 1, 2, 1.21).has_value(), false,
           "tracking/menu invalidation clears muzzle sample");
    MuzzleOrigin::State muzzleState;
    expect(muzzleState.Capture({1,0,0}, {0,0,0}, {0,0,0}, 2.0), false,
           "unbound sampling state cannot capture");
    muzzleState.SelectIdentity(1, 2);
    expect(muzzleState.Capture({1,0,0}, {0,0,0}, {0,0,0}, 2.0), true,
           "bound muzzle state captures under one synchronized identity");
    muzzleState.SelectIdentity(1, 2);
    expect(muzzleState.Origin({0,0,0}, {0,0,0}, 2.01).has_value(), true,
           "unchanged identity preserves fresh sample");
    muzzleState.SelectIdentity(1, 3);
    expect(muzzleState.Origin({0,0,0}, {0,0,0}, 2.01).has_value(), false,
           "identity update invalidates sample atomically");
    expect(muzzleState.Capture({1,0,0}, {0,0,0}, {0,0,0}, 2.02), true,
           "new weapon can supply fresh sample");
    muzzleState.Reset();
    expect(muzzleState.Capture({1,0,0}, {0,0,0}, {0,0,0}, 2.03), false,
           "reset clears identity as well as sample");

    float scopedAspect = 0.0f;
    expectNear(ViewmodelAlignment::AspectOr(scopedAspect, 16.0f / 9.0f),
               16.0f / 9.0f, "desktop aspect remains native outside viewmodel draw");
    {
        ViewmodelAlignment::ProjectionScope leftEye(scopedAspect, 1.074f);
        expectNear(ViewmodelAlignment::AspectOr(scopedAspect, 16.0f / 9.0f),
                   1.074f, "viewmodel projection uses VR eye aspect, not window aspect");
        {
            ViewmodelAlignment::ProjectionScope nestedView(scopedAspect, 1.2f);
            expectNear(scopedAspect, 1.2f, "nested view uses its own projection aspect");
        }
        expectNear(scopedAspect, 1.074f, "nested view restores the outer eye projection");
    }
    expectNear(scopedAspect, 0.0f, "viewmodel draw restores desktop projection state");
    expectNear(ViewmodelAlignment::AspectOr(std::numeric_limits<float>::quiet_NaN(),
                                          16.0f / 9.0f), 16.0f / 9.0f,
               "nonfinite override cannot corrupt native projection");
    ViewmodelAlignment::Eligibility modelEligibility{true, true, true, true, true, true, false};
    expect(modelEligibility.Allowed(), true, "complete local tracking permits viewmodel correction");
    modelEligibility.ready = false;
    expect(modelEligibility.Allowed(), false, "missing optional hook group preserves legacy viewmodel");
    modelEligibility.ready = true;
    modelEligibility.handValid = false;
    expect(modelEligibility.Allowed(), false, "lost firing hand cannot override model pose or effects");
    modelEligibility.handValid = true;
    modelEligibility.cursorVisible = true;
    expect(modelEligibility.Allowed(), false, "pause menu cannot apply controller viewmodel correction");
    modelEligibility.cursorVisible = false;
    modelEligibility.published = false;
    expect(modelEligibility.Allowed(), false, "initializing runtime cannot apply viewmodel correction");
    ReticleTelemetry reticleTelemetry;
    using ReticleEye = ReticleTelemetry::Eye;
    using ReticleIcon = ReticleTelemetry::Icon;
    using ReticleResult = ReticleTelemetry::Result;
    expect(reticleTelemetry.Record(ReticleEye::Left, ReticleIcon::LeftInvalid,
               0, ReticleResult::Drawn, 1000).has_value(), false,
           "reticle telemetry does not log each icon draw");
    expect(reticleTelemetry.Record(ReticleEye::Left, ReticleIcon::LeftValid,
               128, ReticleResult::Drawn, 1500).has_value(), false,
           "reticle telemetry retains partial alpha until the window closes");
    expect(reticleTelemetry.Record(ReticleEye::Right, ReticleIcon::RightValid,
               255, ReticleResult::Drawn, 2000).has_value(), true,
           "reticle telemetry emits a bounded one-second summary");
    const auto reticleWindow = reticleTelemetry.LastWindow();
    expectInt(reticleWindow.eyes[0].icons[0].zeroAlpha, 1,
              "zero-alpha left portal draw is counted");
    expectInt(reticleWindow.eyes[0].icons[1].partialAlpha, 1,
              "partial-alpha left portal draw is counted");
    expectInt(reticleWindow.eyes[1].icons[3].opaqueAlpha, 1,
              "opaque right portal draw is counted in the correct eye");
    expectInt(reticleWindow.eyes[0].drawn, 2,
              "left eye draw count excludes the right eye");
    expect(reticleTelemetry.Record(ReticleEye::Right, ReticleIcon::RightInvalid,
               -1, ReticleResult::ProjectedOutside, 2010).has_value(), false,
           "reticle telemetry starts a fresh window after emission");
    expectInt(reticleTelemetry.CurrentWindow().eyes[1].outside, 1,
              "projection skips are separate from atlas draws");

    std::atomic<TestPublishedGame*> publishedGame{nullptr};
    TestPublishedGame initializingGame;
    expect(Portal2VRRuntime::IsPublished(publishedGame, &initializingGame), false,
           "render hook bypasses VR before game publication");
    expect(Portal2VRRuntime::PublishInitialized(publishedGame, &initializingGame), false,
           "partially initialized game is not published to renderer");
    expect(publishedGame.load() == nullptr, true,
           "renderer sees no game after initialization failure");
    initializingGame.m_Initialized = true;
    expect(Portal2VRRuntime::PublishInitialized(publishedGame, &initializingGame), true,
           "initialized game is published to renderer");
    expect(publishedGame.load() == &initializingGame, true,
           "renderer sees the initialized game");
    expect(Portal2VRRuntime::IsPublished(publishedGame, &initializingGame), true,
           "render hook may use VR after game publication");

    RenderTargetReadiness targets{{true, true, true}, {true, true, true},
                                  {true, true, true}};
    expect(targets.Ready(), true, "complete stereo and menu targets are ready");
    targets.left.shared = false;
    expect(targets.Ready(), false, "missing left Vulkan share blocks stereo");
    targets.left.shared = true;
    targets.right.surface = false;
    expect(targets.Ready(), false, "missing right D3D surface blocks stereo");
    targets.right.surface = true;
    targets.blank.texture = false;
    expect(targets.Ready(), false, "missing menu texture blocks target readiness");

    expect(Portal2VRViewport::CanUseRecommendedVRSize(false, 1920, 1080), false,
           "failed OpenVR initialization preserves game backbuffer size");
    expect(Portal2VRViewport::CanUseRecommendedVRSize(true, 0, 1080), false,
           "zero OpenVR width preserves game backbuffer size");
    expect(Portal2VRViewport::CanUseRecommendedVRSize(true, 1920, 0), false,
           "zero OpenVR height preserves game backbuffer size");
    expect(Portal2VRViewport::CanUseRecommendedVRSize(true, 1920, 1080), true,
           "valid OpenVR size may override game backbuffer size");

    RenderDiagnosticGate renderDiagnostics;
    expect(renderDiagnostics.First(RenderDiagnosticEvent::MenuSubmission), true,
           "first menu submission is logged");
    expect(renderDiagnostics.First(RenderDiagnosticEvent::MenuSubmission), false,
           "repeated menu submissions are not logged");
    expect(renderDiagnostics.First(RenderDiagnosticEvent::StereoSubmission), true,
           "first stereo submission is logged independently");
    expect(renderDiagnostics.First(RenderDiagnosticEvent::StereoSubmission), false,
           "repeated stereo submissions are not logged");
    expect(renderDiagnostics.First(RenderDiagnosticEvent::HudPaintEligible), true,
           "first eligible HUD paint diagnostic is logged");
    expect(renderDiagnostics.First(RenderDiagnosticEvent::HudPaintEligible), false,
           "eligible HUD paint diagnostic does not spam each frame");
    expect(renderDiagnostics.First(RenderDiagnosticEvent::HudPushInPaint), true,
           "render-target push diagnostic is independent from paint diagnostic");
    expect(renderDiagnostics.First(RenderDiagnosticEvent::CrosshairHudDraw), true,
           "first crosshair draw in the HUD target is logged independently");
    expect(renderDiagnostics.First(RenderDiagnosticEvent::CrosshairHudDraw), false,
           "crosshair HUD draw diagnostic does not spam each frame");

    RenderTargetDiagnosticGate targetDiagnostics;
    int allocations = 0, projections = 0, bounds = 0;
    for (int i = 0; i < 1944; ++i) {
        allocations += targetDiagnostics.Allocation(2528, 2704, false);
        projections += targetDiagnostics.Projection(1280, 720, 2528, 2704, 1.2f, 100.0f, false);
        bounds += targetDiagnostics.HudBounds(1280, 720, 2528, 2704, 0.5f, 0.25f, 0, false);
    }
    expectInt(allocations, 1, "unchanged menu allocations log once in normal mode");
    expectInt(projections, 1, "unchanged projection geometry logs once in normal mode");
    expectInt(bounds, 1, "unchanged successful HUD bounds log once in normal mode");
    expect(targetDiagnostics.Allocation(3000, 2704, false), true, "changed target dimensions log");
    expect(targetDiagnostics.Allocation(3000, 2704, false), false, "changed dimensions then stay quiet");
    expect(targetDiagnostics.Projection(1920, 1080, 2528, 2704, 1.2f, 100.0f, false), true,
           "Source window resize logs new projection geometry");
    expect(targetDiagnostics.Projection(1920, 1080, 2528, 2704, 1.2f, 110.0f, false), true,
           "FOV change logs even when dimensions are unchanged");
    expect(targetDiagnostics.HudBounds(1280, 720, 2528, 2704, 0.6f, 0.25f, 0, false), true,
           "changed HUD crop logs");
    for (int i = 0; i < 3; ++i) {
        expect(targetDiagnostics.Allocation(3000, 2704, true), true, "verbose logs repeated allocations");
        expect(targetDiagnostics.Projection(1920, 1080, 2528, 2704, 1.2f, 110.0f, true), true,
               "verbose logs repeated projection geometry");
        expect(targetDiagnostics.HudBounds(1280, 720, 2528, 2704, 0.6f, 0.25f, 0, true), true,
               "verbose logs repeated HUD bounds");
        expect(targetDiagnostics.HudBounds(1280, 720, 2528, 2704, 0.6f, 0.25f, 12, false), true,
               "repeated HUD bounds failures remain visible without verbose");
    }
    expect(targetDiagnostics.Allocation(3000, 2704, false), false, "disabling verbose resumes suppression");
    expect(targetDiagnostics.HudBounds(1280, 720, 2528, 2704, 0.6f, 0.25f, 0, false), true,
           "HUD bounds recovery logs once");
    expect(targetDiagnostics.HudBounds(1280, 720, 2528, 2704, 0.6f, 0.25f, 0, false), false,
           "recovered HUD bounds stay quiet");

    MenuOverlayPlacement menuPlacement;
    expect(menuPlacement.ShouldAttempt(false, false), false,
           "menu cannot be positioned before the first valid HMD pose");
    expect(menuPlacement.ShouldAttempt(true, true), true,
           "visible menu retries placement after HMD pose becomes valid");
    menuPlacement.RecordResult(false);
    expect(menuPlacement.ShouldAttempt(true, true), true,
           "failed menu placement is retried while visible");
    menuPlacement.RecordResult(true);
    expect(menuPlacement.ShouldAttempt(true, true), false,
           "positioned visible menu does not recapture heading on every frame");
    expect(menuPlacement.ShouldAttempt(false, true), true,
           "hidden menu is positioned again before returning");
    const float menuHmd[3][4] = {{1,0,0,1}, {0,1,0,1.7f}, {0,0,1,2}};
    const auto openedMenu = menuPlacement.UpdatePose(menuHmd, false);
    expect(openedMenu.has_value(), true, "menu opens from the current tracking pose");
    if (openedMenu) {
        expectNear(openedMenu->m[0][3], 1.0f, "menu opens at current HMD x");
        expectNear(openedMenu->m[1][3], 1.45f, "menu opens slightly below eye height");
        expectNear(openedMenu->m[2][3], -1.0f, "menu opens three meters ahead in OpenVR space");
    }
    menuPlacement.RecordResult(true);
    // Move two meters and turn the head 90 degrees while the panel is open.
    const float movedMenuHmd[3][4] = {{0,0,1,3}, {0,1,0,1.7f}, {-1,0,0,2}};
    const auto followedMenu = menuPlacement.UpdatePose(movedMenuHmd, true);
    expect(followedMenu.has_value(), true, "visible menu follows physical translation");
    if (followedMenu) {
        expectNear(followedMenu->m[0][3], 3.0f, "visible menu follows current HMD x");
        expectNear(followedMenu->m[2][3], -1.0f, "visible menu keeps its opening heading");
        expectNear(followedMenu->m[0][0], 1.0f, "visible menu does not rotate with head turns");
    }
    menuPlacement.Invalidate();
    const auto reopenedMenu = menuPlacement.UpdatePose(movedMenuHmd, true);
    expect(reopenedMenu.has_value(), true, "invalidated visible menu captures a fresh opening pose");
    if (reopenedMenu) {
        expectNear(reopenedMenu->m[0][3], 0.0f, "reopening adopts the new facing direction");
        expectNear(reopenedMenu->m[2][3], 2.0f, "reopening uses the current tracking position");
    }
    float badMenuHmd[3][4] = {{1,0,0,0}, {0,1,0,0}, {0,0,1,0}};
    badMenuHmd[0][3] = std::numeric_limits<float>::quiet_NaN();
    expect(menuPlacement.UpdatePose(badMenuHmd, true).has_value(), false,
           "invalid tracking cannot send a nonfinite overlay transform");
    const auto recoveredMenu = menuPlacement.UpdatePose(movedMenuHmd, true);
    expect(recoveredMenu.has_value(), true, "menu recovers when finite tracking returns");
    if (recoveredMenu)
        expectNear(recoveredMenu->m[0][3], 0.0f, "tracking recovery captures current heading");
    menuPlacement.Invalidate();
    const float upwardMenuHmd[3][4] = {{1,0,0,1}, {0,0,1,1.7f}, {0,-1,0,2}};
    const auto upwardMenu = menuPlacement.UpdatePose(upwardMenuHmd, false);
    expect(upwardMenu.has_value(), true, "vertical gaze still yields a usable menu pose");
    if (upwardMenu) {
        expectNear(upwardMenu->m[0][0], 1.0f, "vertical gaze uses a nondegenerate yaw fallback");
        expectNear(upwardMenu->m[2][3], -1.0f, "vertical gaze keeps menu in front of tracking origin heading");
    }

    TestViewportEngine viewportEngine;
    TestViewportGame viewportGame;
    TestViewportVr viewportVr;
    expect(Portal2VRViewport::CanOverrideMenuViewport<TestViewportGame>(nullptr), false,
           "viewport override skips absent game");
    expect(Portal2VRViewport::CanOverrideMenuViewport(&viewportGame), false,
           "viewport override skips game before engine interface resolves");
    viewportGame.m_EngineClient = &viewportEngine;
    expect(Portal2VRViewport::CanOverrideMenuViewport(&viewportGame), false,
           "viewport override skips game before VR is initialized");
    expect(viewportEngine.calls == 0, true,
           "viewport override never queries engine during partial initialization");
    viewportGame.m_VR = &viewportVr;
    expect(Portal2VRViewport::HasInitializedVR(&viewportGame), false,
           "DXVK reset skips an incomplete VR object");
    expect(Portal2VRViewport::CanOverrideMenuViewport(&viewportGame), false,
           "viewport override skips VR object before initialization completes");
    viewportVr.m_IsInitialized = true;
    expect(Portal2VRViewport::HasInitializedVR(&viewportGame), true,
           "DXVK reset may use dimensions after VR initialization completes");
    expect(Portal2VRViewport::CanOverrideMenuViewport(&viewportGame), true,
           "viewport override remains active in menu once dependencies are ready");
    viewportEngine.inGame = true;
    expect(Portal2VRViewport::CanOverrideMenuViewport(&viewportGame), false,
           "viewport override stays off during gameplay");

    const VMatrix quarterTurn{0,-1,0,12, 1,0,0,-5, 0,0,1,3, 0,0,0,1};
    const auto turn = PortalOrientation::Rotation::FromVMatrix(quarterTurn);
    expect(turn.has_value(), true, "rigid translated portal matrix accepted");
    if (turn) {
        expectVectorNear(turn->Rotate({1,0,0}), {0,1,0}, "90 degree portal rotation uses Source axes");
        expectVectorNear(turn->Inverse().Rotate(turn->Rotate({2,3,4})), {2,3,4},
                         "portal transform followed by inverse restores direction");
        const auto twice = turn->Compose(*turn);
        expectVectorNear(twice.Rotate({1,0,0}), {-1,0,0}, "two 90 degree crossings compose to 180");
        expectVectorNear(turn->Rotate({0.3f,0.1f,1.6f}) - turn->Rotate({0.1f,0.1f,1.6f}),
                         {0,0.2f,0}, "head and controller share relative portal rotation");
        expectVectorNear(turn->YawOnly().Rotate({1,0,0}), {0,1,0},
                         "yaw-only wall portal preserves horizontal heading");
    }
    const VMatrix floorExit{0,0,-1,0, 0,1,0,0, 1,0,0,0, 0,0,0,1};
    const auto floorTurn = PortalOrientation::Rotation::FromVMatrix(floorExit);
    expect(floorTurn.has_value(), true, "floor portal pitch matrix accepted");
    if (floorTurn) {
        expectVectorNear(floorTurn->Rotate({1,0,0}), {0,0,1},
                         "wall-to-floor portal can point forward vertically");
        expectVectorNear(floorTurn->YawOnly().Rotate({1,0,0}), {1,0,0},
                         "vertical-forward yaw fallback uses portal left axis");
        expectVectorNear(floorTurn->PreserveHorizon().Rotate({1,0,0}), {0,0,1},
                         "horizon mode retains floor-portal pitch");
    }
    const VMatrix rollPortal{1,0,0,0, 0,0,-1,0, 0,1,0,0, 0,0,0,1};
    const auto rollTurn = PortalOrientation::Rotation::FromVMatrix(rollPortal);
    expect(rollTurn.has_value(), true, "rolled portal matrix accepted");
    if (rollTurn)
        expectVectorNear(rollTurn->PreserveHorizon().Rotate({0,0,1}), {0,0,1},
                         "horizon mode removes portal-induced roll without head tracking input");
    const VMatrix reflected{-1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    expect(PortalOrientation::Rotation::FromVMatrix(reflected).has_value(), false,
           "reflected portal matrix is not a rigid rotation");
    const VMatrix scaled{2,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    expect(PortalOrientation::Rotation::FromVMatrix(scaled).has_value(), false,
           "scaled portal matrix is rejected");
    PortalOrientation::Coordinator portalEvents;
    expect(portalEvents.Queue(1, 10, *turn) == PortalOrientation::QueueResult::Disabled,
           true, "legacy default does not consume experimental portal events");
    portalEvents.SetMode(PortalOrientation::Mode::FullRotation);
    expect(portalEvents.Queue(1, 10, *turn) == PortalOrientation::QueueResult::Queued,
           true, "first local portal event queued");
    expect(portalEvents.Queue(1, 10, *turn) == PortalOrientation::QueueResult::Duplicate,
           true, "duplicate callback in one render interval is ignored");
    const auto firstPortalFrame = portalEvents.Drain(1);
    expect(firstPortalFrame.applied == 1, true, "one portal event applied at frame boundary");
    expectVectorNear(firstPortalFrame.effective.Rotate({1,0,0}), {0,1,0},
                     "full rotation uses linked portal orientation");
    expect(portalEvents.Queue(1, 10, *turn) == PortalOrientation::QueueResult::Duplicate,
           true, "same crossing prediction replay in next frame is ignored");
    portalEvents.Queue(1, 20, turn->Inverse());
    const auto returnPortalFrame = portalEvents.Drain(1);
    expect(returnPortalFrame.applied == 1, true, "reverse crossing applies once");
    expectVectorNear(returnPortalFrame.effective.Rotate({1,0,0}), {1,0,0},
                     "crossing linked portal back restores heading");
    portalEvents.Queue(1, 10, *turn);
    portalEvents.Queue(1, 20, *turn);
    const auto consecutivePortalFrame = portalEvents.Drain(1);
    expect(consecutivePortalFrame.applied == 2, true,
           "two distinct portal crossings before one frame compose in arrival order");
    expectVectorNear(consecutivePortalFrame.effective.Rotate({1,0,0}), {-1,0,0},
                     "two queued quarter turns compose to 180 degrees");
    PortalOrientation::Coordinator rapidReturns;
    rapidReturns.SetMode(PortalOrientation::Mode::FullRotation);
    rapidReturns.Queue(1, 10, *turn);
    rapidReturns.Drain(1);
    rapidReturns.Queue(1, 20, *turn);
    rapidReturns.Queue(1, 10, *turn);
    expect(rapidReturns.Drain(1).applied == 2, true,
           "distinct intervening crossing permits quick return through prior portal");
    portalEvents.Queue(1, 30, *turn);
    const auto otherPlayerFrame = portalEvents.Drain(2);
    expect(otherPlayerFrame.applied == 0, true,
           "player replacement discards pending portal event");
    expect(otherPlayerFrame.playerChanged, true,
           "player replacement explicitly reports rig reset even without applied event");
    expectVectorNear(otherPlayerFrame.effective.Rotate({1,0,0}), {1,0,0},
                     "player replacement resets old world alignment");
    portalEvents.SetMode(PortalOrientation::Mode::YawOnly);
    portalEvents.Queue(2, 40, *floorTurn);
    const auto yawPortalFrame = portalEvents.Drain(2);
    expectVectorNear(yawPortalFrame.effective.Rotate({1,0,0}), {1,0,0},
                     "yaw-only floor crossing uses stable left-axis fallback");
    portalEvents.SetMode(PortalOrientation::Mode::PreserveHorizon);
    portalEvents.Queue(2, 50, *rollTurn);
    const auto horizonPortalFrame = portalEvents.Drain(2);
    expectVectorNear(horizonPortalFrame.effective.Rotate({0,0,1}), {0,0,1},
                     "horizon mode removes portal roll for entire rig");
    portalEvents.Queue(2, 60, *turn);
    portalEvents.CancelPending();
    expect(portalEvents.Drain(2).applied == 0, true,
           "recenter or tracking loss cancels a pending portal event");
    PortalOrientation::Coordinator resumedEvents;
    resumedEvents.SetMode(PortalOrientation::Mode::FullRotation);
    resumedEvents.Queue(1, 30, *turn);
    resumedEvents.Drain(1);
    resumedEvents.CancelPending();
    expect(resumedEvents.Queue(1, 30, *turn) == PortalOrientation::QueueResult::Queued,
           true, "focus loss clears old portal duplicate window");
    PortalOrientation::RigAnchor portalRig;
    portalRig.Reanchor({10,20,30}, {10,20,30});
    const Vector afterPortalHead = portalRig.MapHmd({11,20,30}, *turn);
    expectVectorNear(afterPortalHead, {10,21,30},
                     "head displacement after portal follows linked world heading");
    expectVectorNear(portalRig.MapRelative({0.2f,0,0}, *turn), {0,0.2f,0},
                     "hand displacement uses same portal mapping as head");
    portalRig.Reanchor({0,0,0}, {0,0,0});
    expectVectorNear(portalRig.MapHmd({0,0,0}, *turn), {0,0,0},
                     "explicit recenter resets the virtual head offset");
    expectVectorNear(portalRig.MapHmd({1,0,0}, *turn), {0,1,0},
                     "post-recenter physical delta retains portal orientation");

    UiInput::MenuPointerState menuMouse;
    expect(menuMouse.Press() == UiInput::MouseTransition::Press, true,
           "menu press creates one synthetic down event");
    menuMouse.ConfirmSent(UiInput::MouseTransition::Press, true);
    expect(menuMouse.Press() == UiInput::MouseTransition::None, true,
           "held menu selection does not repeat mouse down");
    expect(menuMouse.LoseFocus() == UiInput::MouseTransition::Release, true,
           "lost hover or menu focus releases a held synthetic click");
    menuMouse.ConfirmSent(UiInput::MouseTransition::Release, true);
    expect(menuMouse.Release() == UiInput::MouseTransition::None, true,
           "late mouse up after focus loss is ignored");
    expect(menuMouse.Press() == UiInput::MouseTransition::Press, true,
           "next menu click still works after focus recovery");
    menuMouse.ConfirmSent(UiInput::MouseTransition::Press, true);
    expect(menuMouse.Release() == UiInput::MouseTransition::Release, true,
           "ordinary release emits one up event");
    menuMouse.ConfirmSent(UiInput::MouseTransition::Release, true);
    expect(menuMouse.PendingRelease() == UiInput::MouseTransition::None, true,
           "successful mouse up leaves no pending release");

    UiInput::MenuPointerState failedMenuMouse;
    expect(failedMenuMouse.Press() == UiInput::MouseTransition::Press, true,
           "failed mouse down is attempted once");
    failedMenuMouse.ConfirmSent(UiInput::MouseTransition::Press, false);
    expect(failedMenuMouse.Release() == UiInput::MouseTransition::None, true,
           "failed mouse down does not create a phantom held click");
    expect(failedMenuMouse.Press() == UiInput::MouseTransition::Press, true,
           "a later click may retry after failed mouse down");
    failedMenuMouse.ConfirmSent(UiInput::MouseTransition::Press, true);
    expect(failedMenuMouse.Release() == UiInput::MouseTransition::Release, true,
           "mouse up is requested after a delivered down");
    failedMenuMouse.ConfirmSent(UiInput::MouseTransition::Release, false);
    expect(failedMenuMouse.PendingRelease() == UiInput::MouseTransition::Release, true,
           "failed mouse up remains pending for next frame");
    expect(failedMenuMouse.Press() == UiInput::MouseTransition::None, true,
           "new down is blocked until pending mouse up succeeds");
    failedMenuMouse.ConfirmSent(failedMenuMouse.PendingRelease(), true);
    expect(failedMenuMouse.PendingRelease() == UiInput::MouseTransition::None, true,
           "successful retry clears pending mouse up");
    expect(failedMenuMouse.Press() == UiInput::MouseTransition::Press, true,
           "normal clicks resume after mouse up retry");
    const auto mainTopLeft = UiInput::MapMenuPointer(0, 1080, 1920, 1080, 1280, 720, false);
    expect(mainTopLeft && mainTopLeft->x == 0 && mainTopLeft->y == 0, true,
           "main-menu overlay top-left maps to desktop top-left");
    const auto mainBottomRight = UiInput::MapMenuPointer(1920, 0, 1920, 1080, 1280, 720, false);
    expect(mainBottomRight && mainBottomRight->x == 1279 && mainBottomRight->y == 719, true,
           "main-menu overlay edges clamp to desktop bounds");
    const auto pausePoint = UiInput::MapMenuPointer(100, 1000, 1920, 1200, 800, 600, true);
    expect(pausePoint && pausePoint->x == 100 && pausePoint->y == 200, true,
           "pause-menu crop retains existing render-texture pointer convention");
    expect(UiInput::MapMenuPointer(std::numeric_limits<float>::quiet_NaN(), 0,
                                  1920, 1080, 800, 600, false).has_value(), false,
           "nonfinite overlay coordinates cannot reach VGUI");

    RoomscaleMotion::Eligibility roomscaleGate{true, true, true, true, false, true};
    expect(RoomscaleMotion::HasManualInput(0, 0, 0, false), false,
           "idle command permits physical movement");
    expect(RoomscaleMotion::HasManualInput(0, 0, 0, true), true,
           "directional button without float movement still suppresses motor");
    expect(RoomscaleMotion::HasManualInput(0, -20, 0, false), true,
           "stick or keyboard movement suppresses motor");
    expect(RoomscaleMotion::HasManualInput(std::numeric_limits<float>::quiet_NaN(), 0, 0, false), true,
           "malformed input cannot receive additional motor movement");
    expect(roomscaleGate.Allowed(), true, "valid LegacyYaw gameplay permits experimental motor");
    auto rejectedGate = roomscaleGate;
    rejectedGate.sixDof = false;
    expect(rejectedGate.Allowed(), false, "motor requires positional tracking mode");
    rejectedGate = roomscaleGate; rejectedGate.trackingValid = false;
    expect(rejectedGate.Allowed(), false, "motor requires a valid HMD pose");
    rejectedGate = roomscaleGate; rejectedGate.legacyYaw = false;
    expect(rejectedGate.Allowed(), false, "motor cannot combine with unverified 3D portal orientation");
    rejectedGate = roomscaleGate; rejectedGate.gameplay = false;
    expect(rejectedGate.Allowed(), false, "motor is disabled outside a level");
    rejectedGate = roomscaleGate; rejectedGate.cursorVisible = true;
    expect(rejectedGate.Allowed(), false, "motor is disabled in pause menus");
    rejectedGate = roomscaleGate; rejectedGate.hasPlayer = false;
    expect(rejectedGate.Allowed(), false, "motor is disabled without a local player");

    // A body echo must remove the same displacement from the visual offset.
    // Wrong-sign compensation or open-loop commands fail these fixtures.
    const auto motorTime = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1);
    RoomscaleMotion::Motor motor;
    motor.OnRender({100, 200, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    expect(motor.OnCommand(1, {1, 0, 0}, false, motorTime).has_value(), false,
           "roomscale baseline does not request movement");
    auto motorView = motor.OnRender({100, 200, 64}, {4, 0, 2}, 2, 1, 43.2f, motorTime);
    auto motorMove = motor.OnCommand(2, {1, 0, 0}, false, motorTime);
    expect(motorMove.has_value(), true, "physical step requests bounded Source movement");
    if (motorMove) {
        expectNear(motorMove->forward, 64.0f, "motor applies positional feedback gain");
        expectNear(motorMove->side, 0.0f, "motor does not add a perpendicular step");
    }
    expectNear(motorView.x, 4.0f, "camera follows head before body accepts step");
    expectNear(motorView.z, 2.0f, "motor preserves vertical HMD motion");
    expect(motor.OnCommand(2, {1, 0, 0}, false, motorTime).has_value(), false,
           "motor does not inject twice into a repeated command");
    motorView = motor.OnRender({104, 200, 64}, {4, 0, 2}, 2, 1, 43.2f, motorTime);
    expectNear(motorView.x, 0.0f, "accepted body displacement is not added to head twice");
    expect(motor.OnCommand(3, {1, 0, 0}, false, motorTime).has_value(), false,
           "accepted movement stops correction commands");
    motor.Reset();
    motorView = motor.OnRender({500, 500, 64}, {4, 0, 2}, 3, 1, 43.2f, motorTime);
    expectNear(motorView.x, 0.0f, "portal reset preserves compensated camera offset");
    expect(motor.OnCommand(4, {1, 0, 0}, false, motorTime).has_value(), false,
           "portal reset discards old movement target");
    motor.Reset(true);
    motorView = motor.OnRender({500, 500, 64}, {0, 0, 0}, 4, 1, 43.2f, motorTime);
    expectNear(motorView.x, 0.0f, "explicit recenter clears visual compensation");

    // A vertical funnel lifts the body and pulls it slowly to its axis while the
    // head stays still. On the ground the same slow drift is walked back.
    RoomscaleMotion::Motor groundDrift;
    groundDrift.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    (void)groundDrift.OnCommand(1, {1, 0, 0}, false, motorTime);
    int groundRequests = 0;
    for (int frame = 1; frame <= 30; ++frame) {
        groundDrift.OnRender({0.3f * frame, 0, 64}, {0, 0, 0}, 1 + frame, 1, 43.2f, motorTime);
        if (groundDrift.OnCommand(1 + frame, {1, 0, 0}, false, motorTime)) ++groundRequests;
    }
    expect(groundRequests > 20, true, "slow drift on the ground is walked back");

    RoomscaleMotion::Motor funnelMotor;
    funnelMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    (void)funnelMotor.OnCommand(1, {1, 0, 0}, false, motorTime);
    int funnelRequests = 0;
    Vector funnelView{0, 0, 0};
    for (int frame = 1; frame <= 30; ++frame) {
        funnelView = funnelMotor.OnRender({0.3f * frame, 0, 64.0f + 3.0f * frame}, {0, 0, 0},
                                          1 + frame, 1, 43.2f, motorTime, true);
        if (funnelMotor.OnCommand(1 + frame, {1, 0, 0}, false, motorTime)) ++funnelRequests;
    }
    expectInt(funnelRequests, 0, "a funnel's pull is never walked back");
    expectNear(funnelView.x, 0.0f, "the camera rides with the body in a funnel");
    expectInt(static_cast<int>(funnelMotor.TakeSummary().airborneCommands), 0,
              "a still head leaves nothing pending in the air");
    funnelView = funnelMotor.OnRender({9.3f, 0, 160}, {3, 0, 0}, 32, 1, 43.2f, motorTime, true);
    expectNear(funnelView.x, 3.0f, "the view still follows the head in the air");
    expect(funnelMotor.OnCommand(32, {1, 0, 0}, false, motorTime).has_value(), false,
           "a head move in the air waits for the ground");
    expectInt(static_cast<int>(funnelMotor.TakeSummary().airborneCommands), 1,
              "held-back walk requests are counted for the log");
    funnelMotor.OnRender({9.3f, 0, 160}, {3, 0, 0}, 33, 1, 43.2f, motorTime, false);
    const auto landed = funnelMotor.OnCommand(33, {1, 0, 0}, false, motorTime);
    expect(landed.has_value(), true, "after landing the body walks under the head");
    if (landed) expectNear(landed->forward, 48.0f, "landing walks off only the head's own movement");

    // A moving floor carries the walk target: a head leaning sideways in Mel's tram is
    // walked sideways, never back along the track (headset test 2026-11-23).
    RoomscaleMotion::Motor tramMotor;
    RoomscaleMotion::Ground tram{{77, {500, 0, 0}, 0.0f}, {77, {500, 0, 0}, 0.0f}};
    tramMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime, false, tram);
    int tramRequests = 0, tramBackwards = 0, tramWrongSide = 0;
    for (int frame = 1; frame <= 40; ++frame) {
        tram.part.origin.x = tram.root.origin.x = 500.0f + 2.0f * frame;
        const float lean = 0.6f * (std::min)(frame, 10);
        tramMotor.OnRender({2.0f * frame, 0, 64}, {0, lean, 0}, 1 + frame, 1, 43.2f, motorTime, false, tram);
        const auto step = tramMotor.OnCommand(frame, {1, 0, 0}, false, motorTime);
        if (!step) continue;
        ++tramRequests;
        if (step->forward < -0.5f) ++tramBackwards;
        if (step->side > -1.0f) ++tramWrongSide;
    }
    expect(tramRequests > 25, true, "a lean on a moving floor is still walked");
    expectInt(tramBackwards, 0, "the floor's travel is never walked back");
    expectInt(tramWrongSide, 0, "the walk follows the head's own lean");
    auto tramSummary = tramMotor.TakeSummary();
    expectInt(static_cast<int>(tramSummary.ridingFrames), 40, "every frame of the ride is counted");
    expectNear(tramSummary.carriedUnits, 80.0f, "the carried distance is the floor's travel");
    expect(tramSummary.ridingCommands == static_cast<std::uint64_t>(tramRequests), true,
           "walk requests while riding are counted");

    // A whole ride in a closed loop, at a real head's speed (see RideTram).
    const TramRide parked = RideTram(0.0f, TramFloor::OnePart);
    expect(parked.requests > 50 && parked.endLag < 1.0f, true, "a real step on a floor at rest is walked");
    expectInt(parked.ridingFrames, 0, "a floor at rest is no ride");
    const TramRide ride = RideTram(1.27f, TramFloor::OnePart);
    expect(ride.endLag < 1.0f, true, "a real step in the moving tram is walked");
    expect(ride.maximumDrift < 1.0f, true, "the moving tram never pushes the body along the track");
    expect(ride.maximumEyeError < 0.01f, true, "the eyes stay on the real head in the moving tram");
    expect(std::abs(ride.requests - parked.requests) <= 2, true, "the ride walks exactly like the parked tram");
    const TramRide twoParts = RideTram(1.27f, TramFloor::ChangingParts);
    expect(twoParts.endLag < 1.0f && twoParts.maximumDrift < 1.0f, true,
           "stepping between parts of one train on every frame changes nothing");
    const TramRide unseenFloor = RideTram(1.27f, TramFloor::Unknown);
    expect(unseenFloor.endLag > 10.0f, true, "without the floor the step is lost: the fixture shows the old fault");

    // Motion the floor does not explain still starts afresh; the floor's own does not.
    RoomscaleMotion::Motor pushedMotor;
    RoomscaleMotion::Ground pushFloor{{55, {0, 0, 0}, 0.0f}, {55, {0, 0, 0}, 0.0f}};
    pushedMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime, false, pushFloor);
    pushFloor.part.origin.x = pushFloor.root.origin.x = 2.0f;
    pushedMotor.OnRender({7, 0, 64}, {0, 0, 0}, 2, 1, 43.2f, motorTime, false, pushFloor);
    expect(pushedMotor.OnCommand(1, {1, 0, 0}, false, motorTime).has_value(), false,
           "a push on a moving floor starts afresh and is not walked back");

    // Stepping from one vehicle to another, or off it, carries nothing.
    RoomscaleMotion::Motor changeMotor;
    changeMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime, false,
                         {{10, {0, 0, 0}, 0.0f}, {1, {0, 0, 0}, 0.0f}});
    changeMotor.OnRender({0, 0, 64}, {0, 0, 0}, 2, 1, 43.2f, motorTime, false,
                         {{20, {9, 0, 0}, 0.0f}, {2, {9, 0, 0}, 0.0f}});
    changeMotor.OnRender({0, 0, 64}, {0, 0, 0}, 3, 1, 43.2f, motorTime, false, {});
    expectInt(static_cast<int>(changeMotor.TakeSummary().ridingFrames), 0,
              "another vehicle's floor, or the world, carries nothing");

    // In the air the body already takes the anchor along: the floor is not added on top.
    RoomscaleMotion::Motor hopMotor;
    RoomscaleMotion::Ground hopFloor{{56, {0, 0, 0}, 0.0f}, {56, {0, 0, 0}, 0.0f}};
    hopMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime, false, hopFloor);
    hopFloor.part.origin.x = hopFloor.root.origin.x = 2.0f;
    hopMotor.OnRender({2, 0, 70}, {0, 0, 0}, 2, 1, 43.2f, motorTime, true, hopFloor);
    expectInt(static_cast<int>(hopMotor.TakeSummary().ridingFrames), 0, "a hop in the tram is not carried twice");
    hopMotor.OnRender({2, 0, 64}, {0, 0, 0}, 3, 1, 43.2f, motorTime, false, hopFloor);
    expect(hopMotor.OnCommand(1, {1, 0, 0}, false, motorTime).has_value(), false,
           "landing in the tram leaves nothing to walk");

    // A turning floor carries the target around its origin.
    RoomscaleMotion::Motor turnMotor;
    RoomscaleMotion::Ground turntable{{88, {100, 0, 0}, 0.0f}, {88, {100, 0, 0}, 0.0f}};
    turnMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime, false, turntable);
    int turnRequests = 0, turnOffLean = 0;
    for (int frame = 1; frame <= 40; ++frame) {
        const float yaw = 1.5f * frame;
        const float radians = yaw * 3.14159265f / 180.0f;
        turntable.part.yaw = turntable.root.yaw = yaw;
        const Vector body{100.0f - 100.0f * std::cos(radians), -100.0f * std::sin(radians), 64};
        const float lean = 0.6f * (std::min)(frame, 10);
        turnMotor.OnRender(body, {0, lean, 0}, 1 + frame, 1, 43.2f, motorTime, false, turntable);
        const auto step = turnMotor.OnCommand(frame, {1, 0, 0}, false, motorTime);
        if (!step) continue;
        ++turnRequests;
        if (std::fabs(step->forward) > 0.5f) ++turnOffLean;
    }
    expect(turnRequests > 25, true, "a lean on a turning floor is still walked");
    expectInt(turnOffLean, 0, "the floor's turn is never walked back");

    // A floor that jumps is not followed; the body's jump starts afresh.
    RoomscaleMotion::Motor jumpMotor;
    RoomscaleMotion::Ground jumpFloor{{99, {0, 0, 0}, 0.0f}, {99, {0, 0, 0}, 0.0f}};
    jumpMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime, false, jumpFloor);
    jumpFloor.part.origin.x = jumpFloor.root.origin.x = 400.0f;
    jumpMotor.OnRender({400, 0, 64}, {0, 0, 0}, 2, 1, 43.2f, motorTime, false, jumpFloor);
    expectInt(static_cast<int>(jumpMotor.TakeSummary().ridingFrames), 0, "a teleported floor is no ride");

    RoomscaleMotion::Motor blockedMotor;
    blockedMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    blockedMotor.OnRender({0, 0, 64}, {10, 0, 0}, 2, 1, 43.2f, motorTime);
    motorMove = blockedMotor.OnCommand(1, {1, 0, 0}, false, motorTime);
    expect(motorMove.has_value(), true, "wall-blocked step remains a movement request");
    motorView = blockedMotor.OnRender({0, 0, 64}, {20, 0, 0}, 3, 1, 43.2f, motorTime);
    expectNear(motorView.x, 8.0f, "wall-blocked camera residual is bounded");
    motorMove = blockedMotor.OnCommand(2, {0, 1, 0}, false, motorTime);
    if (motorMove) {
        expectNear(motorMove->forward, 0.0f, "movement projection respects view yaw");
        expectNear(motorMove->side, 175.0f, "movement request has bounded speed");
    } else expect(false, true, "large residual requests movement");
    blockedMotor.OnRender({0, 0, 64}, {10, 0, 0}, 4, 1, 43.2f, motorTime);
    blockedMotor.OnRender({0, 0, 64}, {0, 0, 0}, 5, 1, 43.2f, motorTime);
    expect(blockedMotor.OnCommand(3, {1, 0, 0}, false, motorTime).has_value(), false,
           "return after blocked step does not move body away from original position");
    blockedMotor.OnRender({0, 0, 64}, {0.2f, 0.2f, 0}, 6, 1, 43.2f, motorTime);
    expect(blockedMotor.OnCommand(4, {1, 0, 0}, false, motorTime).has_value(), false,
           "sub-centimeter tracking noise does not drive body");
    blockedMotor.OnRender({0, 0, 64}, {10, 0, 0}, 7, 1, 43.2f, motorTime);
    blockedMotor.Reset();
    blockedMotor.OnRender({100, 0, 64}, {10, 0, 0}, 8, 1, 43.2f, motorTime);
    motorView = blockedMotor.OnRender({100, 0, 64}, {20, 0, 0}, 9, 1, 43.2f, motorTime);
    expectNear(motorView.x, 8.0f, "repeated reset cannot stack wall lean beyond limit");

    RoomscaleMotion::Motor manualMotor;
    manualMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    manualMotor.OnRender({0, 0, 64}, {4, 0, 0}, 2, 1, 43.2f, motorTime);
    expect(manualMotor.OnCommand(1, {1, 0, 0}, true, motorTime).has_value(), false,
           "stick input suppresses roomscale request");
    manualMotor.OnRender({10, 0, 64}, {4, 0, 0}, 2, 1, 43.2f, motorTime);
    expect(manualMotor.OnCommand(2, {1, 0, 0}, false, motorTime).has_value(), false,
           "roomscale does not undo completed stick movement");
    manualMotor.OnRender({10, 0, 64}, {6, 0, 0}, 3, 1, 43.2f, motorTime);
    expect(manualMotor.OnCommand(3, {1, 0, 0}, false, motorTime).has_value(), true,
           "fresh physical movement resumes after stick release");
    expect(manualMotor.OnCommand(4, {1, 0, 0}, false,
                                 motorTime + std::chrono::milliseconds(251)).has_value(), false,
           "missing render feedback prevents stale movement");
    manualMotor.OnRender({10, 0, 64}, {6, 0, 0}, 3, 1, 43.2f, motorTime);
    expect(manualMotor.OnCommand(1, {1, 0, 0}, false, motorTime).has_value(), false,
           "command stream restart reanchors before issuing movement");

    RoomscaleMotion::Motor externalMotor;
    externalMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    externalMotor.OnCommand(1, {1, 0, 0}, false, motorTime);
    externalMotor.OnRender({2, 0, 64}, {0, 0, 0}, 2, 1, 43.2f, motorTime);
    expect(externalMotor.OnCommand(2, {1, 0, 0}, false, motorTime).has_value(), false,
           "idle external anchor motion is not counteracted");
    externalMotor.OnRender({2, 0, 64}, {4, 0, 0}, 3, 1, 43.2f, motorTime);
    motorView = externalMotor.OnRender({100, 0, 64}, {4, 0, 0}, 3, 1, 43.2f, motorTime);
    expect(externalMotor.OnCommand(3, {1, 0, 0}, false, motorTime).has_value(), false,
           "large Source anchor discontinuity cancels old target");
    externalMotor.OnRender({100, 0, 64}, {100, 0, 0}, 4, 1, 43.2f, motorTime);
    expect(externalMotor.OnCommand(4, {1, 0, 0}, false, motorTime).has_value(), false,
           "tracking relocalization is not requested as walking");
    externalMotor.OnRender({std::numeric_limits<float>::quiet_NaN(), 0, 64},
                           {100, 0, 0}, 5, 1, 43.2f, motorTime);
    expect(externalMotor.OnCommand(5, {1, 0, 0}, false, motorTime).has_value(), false,
           "nonfinite anchor disables movement");

    RoomscaleMotion::Motor scaledMotor;
    scaledMotor.OnRender({0, 0, 64}, {10, 0, 0}, 1, 1, 43.2f, motorTime);
    scaledMotor.OnRender({0, 0, 64}, {11.111111f, 0, 0}, 2, 1, 48.0f, motorTime);
    expect(scaledMotor.OnCommand(1, {1, 0, 0}, false, motorTime).has_value(), false,
           "scale transition is not interpreted as physical movement");
    RoomscaleMotion::Motor stalledMotor;
    stalledMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    stalledMotor.OnRender({0, 0, 64}, {4, 0, 0}, 2, 1, 43.2f, motorTime);
    stalledMotor.OnCommand(1, {1, 0, 0}, false, motorTime);
    stalledMotor.OnRender({0, 0, 64}, {4, 0, 0}, 2, 1, 43.2f,
                         motorTime + std::chrono::milliseconds(200));
    stalledMotor.OnRender({0, 0, 64}, {4, 0, 0}, 2, 1, 43.2f,
                         motorTime + std::chrono::milliseconds(300));
    expect(stalledMotor.OnCommand(2, {1, 0, 0}, false,
                                 motorTime + std::chrono::milliseconds(300)).has_value(), false,
           "repeated render cannot refresh an expired HMD pose");
    RoomscaleMotion::Motor preservedMotor;
    preservedMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    preservedMotor.OnRender({0, 0, 64}, {4, 0, 0}, 2, 1, 43.2f, motorTime);
    preservedMotor.Reset();
    motorView = preservedMotor.OnRender({100, 0, 64}, {4, 0, 2}, 3, 1, 43.2f, motorTime);
    expectNear(motorView.x, 4.0f, "reset preserves a nonzero compensated view offset");
    expectVectorNear(preservedMotor.ViewOffset({40, 50, 3}), {4, 0, 3},
                     "head and controller consumers share compensated XY with current vertical offset");

    RoomscaleMotion::Motor replayMotor;
    replayMotor.OnRender({0, 0, 64}, {0, 0, 0}, 1, 1, 43.2f, motorTime);
    replayMotor.OnRender({0, 0, 64}, {4, 0, 0}, 2, 1, 43.2f, motorTime);
    replayMotor.OnCommand(100, {1, 0, 0}, false, motorTime);
    replayMotor.OnCommand(99, {1, 0, 0}, false, motorTime);
    replayMotor.OnRender({0, 0, 64}, {4, 0, 0}, 3, 1, 43.2f, motorTime);
    replayMotor.OnRender({0, 0, 64}, {6, 0, 0}, 4, 1, 43.2f, motorTime);
    expect(replayMotor.OnCommand(100, {1, 0, 0}, false, motorTime).has_value(), false,
           "older callback cannot make an already injected command eligible again");
    replayMotor.Reset(false, true);
    replayMotor.OnRender({0, 0, 64}, {6, 0, 0}, 5, 1, 43.2f, motorTime);
    expect(replayMotor.OnCommand(1, {1, 0, 0}, false, motorTime).has_value(), false,
           "explicit new level stream starts with a fresh target");
    replayMotor.OnRender({0, 0, 64}, {8, 0, 0}, 6, 1, 43.2f, motorTime);
    expect(replayMotor.OnCommand(2, {1, 0, 0}, false, motorTime).has_value(), true,
           "new level stream can request fresh movement using restarted command numbers");

    RoomscaleMotion::StepAccumulator roomscale;
    roomscale.Observe(true, {0.0f, 0.0f, 1.6f}, 1, 0.0f, 43.2f);
    expect(roomscale.Consume(100).has_value(), false, "first HMD sample establishes baseline");
    roomscale.Observe(true, {0.1f, 0.0f, 1.7f}, 2, 0.0f, 43.2f);
    const auto roomscaleStep = roomscale.Consume(101);
    expect(roomscaleStep.has_value(), true, "small fresh HMD step becomes one move intent");
    RoomscaleMotion::StepAccumulator newLevelObservation;
    newLevelObservation.Observe(true, {0, 0, 1.6f}, 1, 0, 43.2f);
    newLevelObservation.Observe(true, {0.1f, 0, 1.6f}, 2, 0, 43.2f);
    newLevelObservation.Consume(500);
    newLevelObservation.Reset(true);
    newLevelObservation.Observe(true, {0, 0, 1.6f}, 3, 0, 43.2f);
    newLevelObservation.Observe(true, {0.1f, 0, 1.6f}, 4, 0, 43.2f);
    expect(newLevelObservation.Consume(1).has_value(), true,
           "observer reset allows diagnostic commands from a new level stream");
    if (roomscaleStep)
        expectVectorNear(*roomscaleStep, {4.32f, 0.0f, 0.0f}, "physical step is horizontal Source units");
    expect(roomscale.Consume(101).has_value(), false, "same command does not repeat physical step");
    expect(roomscale.Consume(102).has_value(), false, "new command without pose does not repeat step");
    roomscale.Reset();
    roomscale.Observe(true, {1.0f, 0.0f, 1.6f}, 3, 0.0f, 43.2f);
    roomscale.Observe(true, {1.1f, 0.0f, 1.6f}, 4, 0.0f, 43.2f);
    expect(roomscale.Consume(102).has_value(), false,
           "recenter cannot replay an already consumed command number");

    RoomscaleMotion::StepAccumulator recoveredRoomscale;
    recoveredRoomscale.Observe(true, {0.0f, 0.0f, 1.6f}, 1, 0.0f, 43.2f);
    recoveredRoomscale.Observe(true, {0.1f, 0.0f, 1.6f}, 2, 0.0f, 43.2f);
    expect(recoveredRoomscale.Observe(false, {}, 3, 0.0f, 43.2f) ==
           RoomscaleMotion::Observation::TrackingLost, true, "tracking loss is reported once");
    expect(recoveredRoomscale.Consume(103).has_value(), false, "tracking loss drops unconsumed step");
    expect(recoveredRoomscale.Observe(false, {}, 4, 0.0f, 43.2f) ==
           RoomscaleMotion::Observation::NoStep, true, "repeated invalid pose is quiet");
    expect(recoveredRoomscale.Observe(true, {2.0f, 0.0f, 1.6f}, 5, 0.0f, 43.2f) ==
           RoomscaleMotion::Observation::TrackingRecovered, true, "recovery rebases without teleporting");
    expect(recoveredRoomscale.Consume(104).has_value(), false, "recovery sample has no movement");

    RoomscaleMotion::StepAccumulator discontinuousRoomscale;
    discontinuousRoomscale.Observe(true, {0.0f, 0.0f, 1.6f}, 1, 0.0f, 43.2f);
    discontinuousRoomscale.Observe(true, {0.1f, 0.0f, 1.6f}, 2, 0.0f, 43.2f);
    expect(discontinuousRoomscale.Observe(true, {1.1f, 0.0f, 1.6f}, 3, 0.0f, 43.2f) ==
           RoomscaleMotion::Observation::Discontinuity, true, "large tracking jump is rejected");
    expect(discontinuousRoomscale.Consume(1).has_value(), false, "jump clears earlier queued step");
    discontinuousRoomscale.Observe(true, {1.2f, 0.0f, 1.6f}, 4, 0.0f, 43.2f);
    const auto postJumpStep = discontinuousRoomscale.Consume(2);
    expect(postJumpStep.has_value(), true, "fresh step after discontinuity is accepted");
    if (postJumpStep)
        expectVectorNear(*postJumpStep, {4.32f, 0.0f, 0.0f}, "post-jump baseline is fresh");

    RoomscaleMotion::StepAccumulator changedMapping;
    changedMapping.Observe(true, {0.0f, 0.0f, 1.6f}, 1, 0.0f, 43.2f);
    changedMapping.Observe(true, {0.1f, 0.0f, 1.6f}, 2, 0.0f, 43.2f);
    expect(changedMapping.Observe(true, {0.1f, 0.0f, 1.6f}, 3, 90.0f, 43.2f) ==
           RoomscaleMotion::Observation::MappingChanged, true, "artificial turn rebases pending movement");
    expect(changedMapping.Consume(1).has_value(), false, "turn is not a physical step");
    changedMapping.Observe(true, {0.1f, 0.1f, 1.6f}, 4, 90.0f, 43.2f);
    const auto turnedStep = changedMapping.Consume(2);
    expect(turnedStep.has_value(), true, "physical step after turn remains available");
    if (turnedStep)
        expectVectorNear(*turnedStep, {-4.32f, 0.0f, 0.0f}, "post-turn step uses new mapping");
    changedMapping.Reset();
    changedMapping.Observe(true, {9.0f, 9.0f, 1.6f}, 5, 90.0f, 43.2f);
    expect(changedMapping.Consume(3).has_value(), false, "recenter never generates catch-up step");

    RoomscaleMotion::StepAccumulator invalidRoomscale;
    invalidRoomscale.Observe(true, {0.0f, 0.0f, 1.6f}, 1, 0.0f, 43.2f);
    expect(invalidRoomscale.Observe(true, {std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.6f},
                                    2, 0.0f, 43.2f) ==
           RoomscaleMotion::Observation::InvalidSample, true, "non-finite pose is rejected");
    expect(invalidRoomscale.Consume(1).has_value(), false, "invalid pose has no movement");

    RoomscaleMotion::StepAccumulator accumulatedRoomscale;
    accumulatedRoomscale.Observe(true, {0.0f, 0.0f, 1.6f}, 1, 0.0f, 43.2f);
    accumulatedRoomscale.Observe(true, {0.05f, 0.0f, 1.65f}, 2, 0.0f, 43.2f);
    accumulatedRoomscale.Observe(true, {0.1f, 0.2f, 1.7f}, 3, 0.0f, 43.2f);
    accumulatedRoomscale.Observe(true, {0.2f, 0.2f, 1.7f}, 3, 0.0f, 43.2f);
    expect(accumulatedRoomscale.Consume(0).has_value(), false, "zero command does not consume physical step");
    const auto accumulatedStep = accumulatedRoomscale.Consume(1);
    expect(accumulatedStep.has_value(), true, "pose samples accumulate before command");
    if (accumulatedStep)
        expectVectorNear(*accumulatedStep, {4.32f, 8.64f, 0.0f},
                         "stale pose sequence ignored and vertical motion excluded");
    accumulatedRoomscale.Observe(true, {0.0f, 0.0f, 1.6f}, 4, 0.0f, 43.2f);
    const auto returnStep = accumulatedRoomscale.Consume(2);
    expect(returnStep.has_value(), true, "return walk produces opposite physical intent");
    if (returnStep)
        expectVectorNear(*returnStep, {-4.32f, -8.64f, 0.0f},
                         "return walk cancels open-space intent mathematically");

    const Vector openVrPosition{1.0f, 2.0f, 3.0f};
    const Vector sourceMeters = TrackingSpace::OpenVrToSourceMeters(openVrPosition);
    expectVectorNear(sourceMeters, {-3.0f, -1.0f, 2.0f}, "OpenVR to Source axes");
    expectVectorNear(TrackingSpace::SourceToOpenVrMeters(sourceMeters), openVrPosition,
                     "Source to OpenVR inverse axes");
    expectVectorNear(TrackingSpace::RotateYawDegrees({1.0f, 0.0f, 2.0f}, 90.0f),
                     {0.0f, 1.0f, 2.0f}, "yaw 90 degrees");
    expectVectorNear(TrackingSpace::RotateYawDegrees({1.0f, 0.0f, 2.0f}, 180.0f),
                     {-1.0f, 0.0f, 2.0f}, "yaw 180 degrees");

    TrackingSpace::PlayspaceState seated;
    seated.scale = 50.0f;
    seated.yawDegrees = 90.0f;
    seated.Recenter({2.0f, 3.0f, 1.0f});
    expectVectorNear(seated.HmdOffsetUnits({2.0f, 3.0f, 1.0f}, 70.0f),
                     {0.0f, 0.0f, 0.0f}, "seated recenter at nonzero yaw");
    const Vector seatedHmd{3.0f, 3.0f, 1.2f};
    expectVectorNear(seated.HmdOffsetUnits(seatedHmd, 70.0f),
                     {0.0f, 50.0f, 10.0f}, "seated HMD displacement at scale 50");
    expectVectorNear(seated.ControllerOffsetUnits({3.0f, 4.0f, 1.2f}, seatedHmd, 70.0f),
                     {-50.0f, 50.0f, 10.0f}, "controller uses HMD playspace transform");
    const auto leftOnly = seated.ControllerRelativeOffsetUnits(true,
        {3.0f, 4.0f, 1.2f}, seatedHmd, 70.0f);
    const auto rightLost = seated.ControllerRelativeOffsetUnits(false,
        {4.0f, 3.0f, 1.2f}, seatedHmd, 70.0f);
    expect(leftOnly.has_value(), true, "left position valid without right pose");
    if (leftOnly) expectVectorNear(*leftOnly, {-50.0f, 0.0f, 0.0f}, "left relative playspace offset");
    expect(rightLost.has_value(), false, "lost right position invalid independently");
    const auto rightReconnected = seated.ControllerRelativeOffsetUnits(true,
        {4.0f, 3.0f, 1.2f}, seatedHmd, 70.0f);
    expect(rightReconnected.has_value(), true, "right position recovers from fresh pose");
    if (rightReconnected) expectVectorNear(*rightReconnected,
        {0.0f, 50.0f, 0.0f}, "right relative offset after reconnect");

    TrackingSpace::PlayspaceState standing;
    standing.mode = TrackingSpace::TrackingMode::Standing;
    standing.scale = 50.0f;
    standing.heightOffsetMeters = 0.1f;
    standing.Recenter({2.0f, 3.0f, 1.7f});
    expectVectorNear(standing.HmdOffsetUnits({2.0f, 3.0f, 1.7f}, 70.0f),
                     {0.0f, 0.0f, 20.0f}, "standing floor height uses measured eye height");
    expectVectorNear(standing.HmdOffsetUnits({2.0f, 3.0f, 1.8f}, 70.0f),
                     {0.0f, 0.0f, 25.0f}, "standing HMD height change");
    const auto measuredEyeHeight = TrackingSpace::EyeHeightUnits(72.0f, 5.0f);
    expect(measuredEyeHeight.has_value(), true, "finite Source eye height available");
    if (measuredEyeHeight) expectNear(*measuredEyeHeight, 67.0f, "Source eye height difference");
    expect(TrackingSpace::EyeHeightUnits(std::numeric_limits<float>::quiet_NaN(), 5.0f).has_value(),
           false, "NaN eye position rejected");
    expect(TrackingSpace::EyeHeightUnits(72.0f, std::numeric_limits<float>::infinity()).has_value(),
           false, "infinite player origin rejected");
    const auto standingAnchor = TrackingSpace::StandingEyeAnchorUnits(1.7f, 43.2f);
    expect(standingAnchor.has_value(), true, "standing anchor accepts a tracked HMD height");
    if (standingAnchor)
        expectNear(*standingAnchor, 73.44f, "standing anchor uses the tracking height");
    expect(TrackingSpace::StandingEyeAnchorUnits(0.0f, 43.2f).has_value(), false,
           "standing anchor rejects an uncalibrated floor height");
    expect(TrackingSpace::StandingEyeAnchorUnits(1.7f, std::numeric_limits<float>::infinity()).has_value(),
           false, "standing anchor rejects an invalid scale");
    expectVectorNear(TrackingSpace::ControllerWorldOrigin({10.0f, 20.0f, 30.0f},
        {1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}, true),
        {15.0f, 27.0f, 39.0f}, "controller world origin shares the trace origin");
    expectVectorNear(TrackingSpace::ControllerWorldOrigin({10.0f, 20.0f, 30.0f},
        {1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}, false),
        {11.0f, 22.0f, 33.0f}, "controller world origin respects disabled 6DOF");

    expect(HudCapture::ShouldRedirectTarget(true, true, true, true, false, false), true,
           "opt-in VGUI paint redirects one render target");
    expect(HudCapture::ShouldRedirectTarget(false, true, true, true, false, false), false,
           "default VGUI paint leaves render targets alone");
    expect(HudCapture::ShouldRedirectTarget(true, true, true, false, false, false), false,
           "unrelated render-target pushes are not redirected");
    expect(HudCapture::ShouldRedirectTarget(true, true, true, true, true, false), false,
           "menu paint does not redirect the HUD");
    expect(HudCapture::ShouldRedirectTarget(true, true, true, true, false, true), false,
           "only the first target push per paint is redirected");
    expect(HudCapture::CanCapturePaint(true, true, true, true, true, true, false), true,
           "eligible in-game VGUI paint may capture HUD");
    expect(HudCapture::CanCapturePaint(true, true, true, true, false, true, false), false,
           "VGUI paint before stereo frame cannot capture HUD");
    expect(HudCapture::CanCapturePaint(true, true, true, false, true, true, false), false,
           "missing HUD shared target blocks paint capture");
    expect(HudCapture::CanCapturePaint(true, true, true, true, true, false, false), false,
           "menu VGUI paint cannot capture HUD");
    expect(HudCapture::CanCapturePaint(true, true, true, true, true, true, true), false,
           "visible cursor blocks paint capture");
    const auto croppedHud = HudCapture::WindowTextureCrop(2528, 2704, 1280, 720);
    expect(croppedHud.has_value(), true,
           "window-sized VGUI region can be mapped within the HUD texture");
    if (croppedHud) {
        expectNear(croppedHud->uMax, 0.506329f,
                   "HUD overlay crops to the Source window width");
        expectNear(croppedHud->vMax, 0.266272f,
                   "HUD overlay crops to the Source window height");
    }
    expect(HudCapture::WindowTextureCrop(2528, 2704, 0, 720).has_value(), false,
           "HUD crop rejects an unavailable window size");
    const auto oversizedHud = HudCapture::WindowTextureCrop(1280, 720, 2528, 2704);
    expect(oversizedHud.has_value(), true,
           "oversized windows retain the full HUD texture rather than hiding subtitles");
    if (oversizedHud) {
        expectNear(oversizedHud->uMax, 1.0f, "oversized HUD crop clamps horizontal bounds");
        expectNear(oversizedHud->vMax, 1.0f, "oversized HUD crop clamps vertical bounds");
    }
    HudCapture::RouteState hudRoute;
    expect(hudRoute.ShouldCaptureExplicitly(true, true, false), false,
           "HUD capture initially waits for Source target push");
    expect(hudRoute.ObserveRedirectPaint(false, false), true,
           "eligible paint without a nested target push arms explicit capture");
    expect(hudRoute.AllowsRedirect(), false,
           "explicit capture does not also redirect nested Source pushes");
    expect(hudRoute.ShouldCaptureExplicitly(true, false, false), false,
           "explicit HUD capture skips non-UI paint passes");
    expect(hudRoute.ShouldCaptureExplicitly(true, true, true), false,
           "explicit HUD capture runs at most once before submission");
    expect(hudRoute.ShouldCaptureExplicitly(true, true, false), true,
           "next eligible UI paint captures into the HUD target");
    expect(hudRoute.ObserveExplicitPaint(true), true,
           "unexpected nested target push disables unsafe explicit capture");
    expect(hudRoute.ShouldCaptureExplicitly(true, true, false), false,
           "disabled capture does not reuse an ambiguous render target");
    unsigned nestedPushDepth = 2;
    unsigned nestedPops = 0;
    HudCapture::UnwindNestedTargets(nestedPushDepth, [&] { ++nestedPops; });
    expectInt(nestedPops, 2,
           "explicit capture unwinds unmatched nested pushes before its outer target");
    expectInt(nestedPushDepth, 0,
           "nested target depth is reset only after matching pops");
    HudCapture::UnwindNestedTargets(nestedPushDepth, [&] { ++nestedPops; });
    expectInt(nestedPops, 2,
           "balanced explicit capture needs no nested target pops");
    expect(HudCapture::ShouldForwardPaintPop(true, 0), false,
           "unmatched Source pop cannot remove the explicit HUD target");
    expect(HudCapture::ShouldForwardPaintPop(true, 1), true,
           "Source pop can remove a Source target nested inside the HUD target");
    expect(HudCapture::ShouldForwardPaintPop(false, 0), true,
           "normal paint keeps Source pop behavior unchanged");
    HudCapture::RouteState sourcePushRoute;
    expect(sourcePushRoute.ObserveRedirectPaint(true, false), false,
           "Source target push preserves original redirect strategy");
    expect(sourcePushRoute.AllowsRedirect(), true,
           "original redirect remains available when Source pushes a target");
    expect(AimFeedback::ShouldUseWorldAimMarker(2, true, true, true, true, false), true,
           "opted-in world marker follows a tracked right controller with a weapon");
    expect(AimFeedback::ShouldUseWorldAimMarker(2, false, true, true, true, false), false,
           "a disabled aim line draws nothing");
    expect(AimFeedback::ShouldUseWorldAimMarker(1, true, true, true, true, false), false,
           "head-aim mode does not draw a controller line");
    expect(AimFeedback::ShouldUseWorldAimMarker(2, true, false, true, true, false), false,
           "missing Source debug overlay cannot request a world marker");
    expect(AimFeedback::ShouldUseWorldAimMarker(2, true, true, true, false, false), false,
           "putting away the portal gun removes the world marker");
    expect(AimFeedback::ShouldUseWorldAimMarker(2, true, true, false, true, false), false,
           "lost controller tracking removes the world marker");
    expect(AimFeedback::ShouldUseWorldAimMarker(2, true, true, true, true, true), false,
           "a visible game menu removes the world marker");
    expect(AimFeedback::ShouldInspectActiveWeaponForAim(2, false, true), false,
           "a disabled aim line skips the weapon lookup");
    expect(AimFeedback::ShouldInspectActiveWeaponForAim(2, true, true), true,
           "enabled aim line inspects the active weapon with its overlay available");
    expect(AimFeedback::ShouldInspectActiveWeaponForAim(2, true, false), false,
           "missing overlay does not trigger an unsafe weapon lookup");
    expect(AimFeedback::ShouldInspectActiveWeaponForAim(1, true, true), false,
           "head-aim mode skips the weapon lookup");
    expect(AimFeedback::ShouldShowGunlessAimRing(true, true, false, false, false, true), true,
           "without the gun the ring shows where use points");
    expect(AimFeedback::ShouldShowGunlessAimRing(true, true, true, false, false, true), false,
           "with the gun the beam shows the aim, not the ring");
    expect(AimFeedback::ShouldShowGunlessAimRing(false, true, false, false, false, true), false,
           "head-aimed use draws no controller ring");
    expect(AimFeedback::ShouldShowGunlessAimRing(true, true, false, false, true, true), false,
           "a held object is the pointer while it is held");
    expect(AimFeedback::ShouldShowGunlessAimRing(true, true, false, true, false, true), false,
           "a visible game menu removes the ring");
    expect(AimFeedback::ShouldShowGunlessAimRing(true, true, false, false, false, false), false,
           "pointing at nothing draws no ring");
    expect(AimFeedback::ShouldShowGunlessAimRing(true, false, false, false, false, true), false,
           "missing Source debug overlay draws no ring");
    expectNear(AimFeedback::GunlessRingRadius(100.0f, false), 1.2f, "the ring keeps about the same angle");
    expectNear(AimFeedback::GunlessRingRadius(5.0f, false), AimFeedback::kGunlessRingMinRadius,
               "up close the ring keeps a visible size");
    expectNear(AimFeedback::GunlessRingRadius(5000.0f, false), AimFeedback::kGunlessRingMaxRadius,
               "far away the ring stays below a cube's face");
    expectNear(AimFeedback::GunlessRingRadius(100.0f, true), 1.5f, "on a usable thing the ring grows a little");
    expectNear(AimFeedback::GunlessRingRadius(std::nanf(""), false), AimFeedback::kGunlessRingMinRadius,
               "a broken distance still gives a sane ring");
    {
        const Vector wallPoint{50, 0, 10}, wallNormal{-1, 0, 0};
        const auto ring = AimFeedback::RingTriangles(wallPoint, wallNormal * 3.0f, 2.0f, 1.0f, 12);
        expect(ring.size() == 12u * 4u, true, "each ring segment is two quads' triangles in both windings");
        bool inPlane = true, inBand = true;
        for (const auto &triangle : ring) {
            for (const Vector &corner : triangle) {
                inPlane = inPlane && std::fabs(corner.x - (wallPoint.x - AimFeedback::kGunlessRingLift)) < 0.001f;
                const float r = std::sqrt((corner.y - wallPoint.y) * (corner.y - wallPoint.y) +
                                          (corner.z - wallPoint.z) * (corner.z - wallPoint.z));
                inBand = inBand && (std::fabs(r - 2.0f) < 0.001f || std::fabs(r - 1.0f) < 0.001f);
            }
        }
        expect(inPlane, true, "the ring lies on the surface, lifted toward the controller");
        expect(inBand, true, "every ring corner sits on the inner or outer circle");
        const auto floorRing = AimFeedback::RingTriangles(Vector{0, 0, 0}, Vector{0, 0, 1}, 2.0f, 1.0f, 8);
        expect(floorRing.size() == 8u * 4u && std::fabs(floorRing[0][0].z - AimFeedback::kGunlessRingLift) < 0.001f,
               true, "a ring on the floor lies flat");
        expect(AimFeedback::RingTriangles(wallPoint, Vector{0, 0, 0}, 2.0f, 1.0f).empty(), true,
               "a hit without a surface normal draws no ring");
        expect(AimFeedback::RingTriangles(wallPoint, wallNormal, 1.0f, 2.0f).empty(), true,
               "an inside-out ring is refused");
    }
    expect(AimFeedback::GunlessRingInReach(60.0f, false), true, "the ring shows within the hand's +use reach");
    expect(AimFeedback::GunlessRingInReach(81.0f, false), false, "the ring hides past the +use reach");
    expect(AimFeedback::GunlessRingInReach(100.0f, true), true,
           "a target the game offers keeps the ring a little farther");
    expect(AimFeedback::GunlessRingInReach(120.0f, true), false, "a far target hides the ring too");
    expect(AimFeedback::GunlessRingInReach(std::nanf(""), false), false, "an unknown distance hides the ring");
    expectVectorNear(AimFeedback::GunlessRingNormal(Vector{0, 0, 2}, Vector{1, 0, 0}), {0, 0, 1},
                     "a surface normal is kept, normalized");
    expectVectorNear(AimFeedback::GunlessRingNormal(Vector{0, 0, 0}, Vector{0, 3, 0}), {0, -1, 0},
                     "without a normal the ring faces the hand");
    {
        const AimFeedback::RayHit track{90.0f, Vector{0, 0, 1}, true};    // the client's, under the tram
        const AimFeedback::RayHit floor{45.0f, Vector{0, 0, 1}, true};    // the server's tram floor
        const AimFeedback::RayHit none{};
        expect(AimFeedback::NearerRingHit(track, floor, 0.02f, 1.0f).distance == 45.0f, true,
               "the server's nearer floor wins over the client's trace through it");
        expect(AimFeedback::NearerRingHit(none, floor, 0.02f, 1.0f).hit, true,
               "the server's hit shows the ring where the client's trace found nothing");
        expect(AimFeedback::NearerRingHit(floor, track, 0.02f, 1.0f).distance == 45.0f, true,
               "a nearer client hit stays");
        expect(AimFeedback::NearerRingHit(track, floor, 0.5f, 1.0f).distance == 90.0f, true,
               "a stale server trace is ignored");
        expect(AimFeedback::NearerRingHit(track, floor, -1.0f, 1.0f).distance == 90.0f, true,
               "no server trace yet keeps the client's");
        expectNear(AimFeedback::NearerRingHit(track, floor, 0.02f, std::cos(10.0f * 3.14159265f / 180.0f)).distance,
                   90.0f, "after a quick turn the last tick's distance is not laid on the new line");
        expect(AimFeedback::NearerRingHit(track, none, 0.02f, 1.0f).distance == 90.0f, true,
               "a server trace that hit nothing changes nothing");
    }
    expect(UseTarget::HiddenBehindHit(40.0f, 68.0f), true,
           "a pick behind the floor the gun's line stops on is refused");
    expect(UseTarget::HiddenBehindHit(40.0f, 43.0f), false, "a button flush with the wall the line grazes stays");
    expect(UseTarget::HiddenBehindHit(1024.0f, 60.0f), false, "a line that hits nothing hides nothing");
    {
        // Reloaded's future pedestal in sp_a1_pr_map_005 (switch002.mdl at 1056 1232 -119.8) and its
        // func_button (*132, 8x8x5 units at 1056 1234 -76).
        const float pedestalMins[3] = {1046.0f, 1222.0f, -119.8f};
        const float pedestalMaxs[3] = {1066.0f, 1242.0f, -74.0f};
        expect(UseTarget::ButtonBodyCandidate(pedestalMins, pedestalMaxs, 60.0f), true,
               "a pedestal the gun points at within reach is a button body");
        expect(UseTarget::ButtonBodyCandidate(pedestalMins, pedestalMaxs, 140.0f), false,
               "a pedestal across the room is not");
        const float worldMins[3] = {-8192.0f, -8192.0f, -8192.0f};
        const float worldMaxs[3] = {8192.0f, 8192.0f, 8192.0f};
        expect(UseTarget::ButtonBodyCandidate(worldMins, worldMaxs, 40.0f), false,
               "the world, or a wall, is no button body: a wall button still needs the line");
        const float flatMins[3] = {0.0f, 0.0f, 0.0f};
        const float flatMaxs[3] = {64.0f, 96.5f, 8.0f};
        expect(UseTarget::ButtonBodyCandidate(flatMins, flatMaxs, 40.0f), false, "a body wider than 96 units is not");
        const float invertedMaxs[3] = {-1.0f, 10.0f, 10.0f};
        expect(UseTarget::ButtonBodyCandidate(flatMins, invertedMaxs, 40.0f), false, "inverted bounds are not");
        float start[3], end[3];
        UseTarget::ButtonProbe(pedestalMins, pedestalMaxs, start, end);
        expectNear(start[0], 1056.0f, "the probe runs through the middle of the pedestal (x)");
        expectNear(start[1], 1232.0f, "the probe runs through the middle of the pedestal (y)");
        expect(start[2] > -72.0f && end[2] < -77.2f, true, "the probe spans the whole 5-unit button on the cap");
        expect(end[0] == start[0] && end[1] == start[1], true, "the probe is vertical");
        expect(UseTarget::ButtonOnBody("func_button"), true, "a func_button on the pedestal takes the aim");
        expect(UseTarget::ButtonOnBody("prop_weighted_cube"), false, "a cube left on a pedestal does not");
        expect(UseTarget::ButtonOnBody(nullptr), false, "an unnamed entity does not");
        // From the hand, the 2026-12-03 headset test logged the buttons 41 to 110 units away.
        expect(UseTarget::ButtonWithinReach(41.0f), true, "a pedestal button in front of the player is taken");
        expect(UseTarget::ButtonWithinReach(100.0f), true, "the game's own 100-unit reach still counts");
        expect(UseTarget::ButtonWithinReach(110.0f), false, "a button past the game's reach is not taken");
        expect(UseTarget::ButtonWithinReach(-1.0f), false, "a negative distance is not taken");
        expect(UseTarget::ButtonWithinReach(std::nanf("")), false, "an unknown distance is not taken");
    }
    {
        using UseTarget::PedestalPick;
        // PedestalPickFor(run, pressed, gameSearched, gamePicked, buttonAimed)
        UseTarget::SearchRun run;
        // Pointing at the pedestal without a press: the game does not search, nothing is pressed
        // (headset test 2026-12-03 pressed it here).
        expect(UseTarget::PedestalPickFor(run, false, false, false, true) == PedestalPick::Keep, true,
            "an aimed pedestal is not pressed without a press");
        expect(UseTarget::PedestalPickFor(run, false, false, false, true) == PedestalPick::Keep, true,
            "nor in any later tick without a press");
        // The press: the game searches and finds nothing past the rim; the button is the pick.
        expect(UseTarget::PedestalPickFor(run, true, true, false, true) == PedestalPick::Take, true,
            "a press on an aimed pedestal takes its button");
        // The window stays open after a pick the game did not make: no second press.
        expect(UseTarget::PedestalPickFor(run, false, true, false, true) == PedestalPick::Drop, true,
            "the rest of the press's window does not press it again");
        expect(UseTarget::PedestalPickFor(run, false, true, true, false) == PedestalPick::Drop, true,
            "nor anything the game finds in that window");
        expect(UseTarget::PedestalPickFor(run, false, false, false, true) == PedestalPick::Keep, true,
            "the window ends");
        // A press away from the pedestal, then the gun reaches it within the window, as in the game.
        expect(UseTarget::PedestalPickFor(run, true, true, false, false) == PedestalPick::Keep, true,
            "a press at nothing keeps the game's empty answer");
        expect(UseTarget::PedestalPickFor(run, false, true, false, true) == PedestalPick::Take, true,
            "the gun reaching the pedestal within the window takes the button");
        // A second press while the first window is still open opens a new one.
        expect(UseTarget::PedestalPickFor(run, true, true, false, true) == PedestalPick::Take, true,
            "a quick second press takes the button again");
        // The game's own pick is left alone and closes the window.
        UseTarget::SearchRun own;
        expect(UseTarget::PedestalPickFor(own, true, true, true, false) == PedestalPick::Keep, true,
            "the game's own pick stands");
        expect(UseTarget::PedestalPickFor(own, false, false, false, false) == PedestalPick::Keep, true,
            "and the game closes its window itself");
    }
    expect(UseTarget::PressUsable(0x8), false, "a tram part with only its train's directional use is no target");
    expect(UseTarget::PressUsable(0x8 | 0x10 | 0x80), false, "other caps bits beside directional use add nothing");
    expect(UseTarget::PressUsable(0x1), true, "an impulse-use button is a target");
    expect(UseTarget::PressUsable(0x2 | 0x8), true, "continuous use counts even beside directional use");
    expect(UseTarget::PressUsable(0x4), true, "an on/off use target counts");
    expect(UseTarget::UnseenModel(10, 0, false, "npc_personality_core"), true, "an invisible model (Mel's @cave core) is no target");
    expect(UseTarget::UnseenModel(0, 0x20, false, "prop_dynamic"), true, "a model with EF_NODRAW is no target");
    expect(UseTarget::UnseenModel(10, 0x20, true, "func_button"), false, "an invisible brush button stays a target");
    expect(UseTarget::UnseenModel(0, 0x10, false, "prop_dynamic"), false, "a drawn model with other effects stays");
    expect(UseTarget::UnseenModel(5, 0, false, "prop_dynamic"), false, "a model in another render mode stays");
    expect(UseTarget::UnseenModel(10, 0, false, "prop_button"), false, "an invisible pedestal button stays a target");
    expect(UseTarget::UnseenModel(10, 0, false, nullptr), true, "an unreadable class name gets no exception");
    {
        // MaterialAbi::Real: the CMaterial behind the queue-friendly wrapper.
        struct Fake { const void *table; void *inner; };
        static const int wrapperTable = 0, materialTable = 0, otherTable = 0;
        Fake material{&materialTable, nullptr};
        Fake wrapper{&wrapperTable, &material};
        Fake stranger{&otherTable, &material};
        expect(MaterialAbi::Real(&wrapper, &wrapperTable, &materialTable) == &material, true,
               "the wrapper's real material is used");
        expect(MaterialAbi::Real(&material, &wrapperTable, &materialTable) == &material, true,
               "an unwrapped material is used as it is");
        expect(MaterialAbi::Real(&stranger, &wrapperTable, &materialTable) == nullptr, true,
               "an unknown vtable leaves the arms drawn");
        expect(MaterialAbi::Real(&wrapper, &wrapperTable, nullptr) == nullptr, true,
               "an unverified material is never touched");
    }
    const auto wallAim = AimFeedback::PrepareWorldAimGeometry(
        Vector{10, 20, 30}, Vector{110, 20, 30});
    expect(wallAim.has_value(), true, "finite wall hit produces aim geometry");
    if (wallAim) {
        expectVectorNear(wallAim->beamEnd, {110, 20, 30},
                         "nearby beam stays at the controller trace endpoint");
    }
    const auto distantAim = AimFeedback::PrepareWorldAimGeometry(
        Vector{10, 20, 30}, Vector{10010, 20, 30});
    expect(distantAim.has_value(), true, "long trace keeps a directional beam");
    if (distantAim) {
        expectVectorNear(distantAim->beamEnd, {10010, 20, 30},
                         "long trace beam reaches the actual shot trace endpoint");
    }
    expect(AimFeedback::PrepareWorldAimGeometry(Vector{0, 0, 0}, Vector{0, 0, 0}).has_value(), false,
           "zero-length aim trace has no beam");
    expect(AimFeedback::PrepareWorldAimGeometry(Vector{0, 0, 0},
        Vector{std::numeric_limits<float>::quiet_NaN(), 0, 0}).has_value(), false,
        "nonfinite aim trace has no beam");
    expectNear(AimFeedback::WorldAimOverlayLifetime(1.0f / 120.0f), 1.25f / 120.0f,
               "120 Hz game cadence limits aim history to roughly one frame");
    expectNear(AimFeedback::WorldAimOverlayLifetime(1.0f / 60.0f), 1.25f / 60.0f,
               "overlay lifetime follows actual game frame cadence rather than HMD refresh");
    expectNear(AimFeedback::WorldAimOverlayLifetime(0.2f), 0.05f,
               "a stalled frame cannot leave a long trail of old aim samples");
    expectNear(AimFeedback::WorldAimOverlayLifetime(0.0f), 1.25f / 90.0f,
               "first frame uses a short fallback interval");
    const Vector eyeForward{1, 0, 0};
    const Vector eyeRight{0, -1, 0};
    const Vector eyeUp{0, 0, 1};
    const auto eyeCenter = AimFeedback::ProjectWorldToEye(
        Vector{10, 0, 0}, Vector{0, 0, 0}, eyeForward, eyeRight, eyeUp,
        90.0f, 1.0f, 1000, 1000);
    expect(eyeCenter.has_value(), true, "world aim endpoint in front of an eye is projectable");
    if (eyeCenter) {
        expectNear(eyeCenter->x, 500.0f, "center hit projects to eye viewport center X");
        expectNear(eyeCenter->y, 500.0f, "center hit projects to eye viewport center Y");
    }
    const auto leftEye = AimFeedback::ProjectWorldToEye(
        Vector{10, 0, 0}, Vector{0, 0.1f, 0}, eyeForward, eyeRight, eyeUp,
        90.0f, 1.0f, 1000, 1000);
    const auto rightEye = AimFeedback::ProjectWorldToEye(
        Vector{10, 0, 0}, Vector{0, -0.1f, 0}, eyeForward, eyeRight, eyeUp,
        90.0f, 1.0f, 1000, 1000);
    expect(leftEye.has_value() && rightEye.has_value(), true,
           "both eye origins can independently project the same world hit");
    if (leftEye && rightEye) {
        expectNear(leftEye->x, 505.0f, "left eye projects the hit to its own screen coordinate");
        expectNear(rightEye->x, 495.0f, "right eye projects the hit to its own screen coordinate");
    }
    expect(AimFeedback::ProjectWorldToEye(Vector{-10, 0, 0}, Vector{0, 0, 0},
        eyeForward, eyeRight, eyeUp, 90.0f, 1.0f, 1000, 1000).has_value(), false,
        "hit behind the eye is not redrawn as a misleading reticle");
    expect(AimFeedback::IsCenteredReticleSprite(612, 318, 56, 84, 1280, 720), true,
           "native center reticle sprite remains eligible for stereo placement");
    expect(AimFeedback::IsCenteredReticleSprite(10, 10, 56, 84, 1280, 720), false,
           "unrelated HUD icons are not relocated to the aim endpoint");
    expect(AimFeedback::IsCenteredReticleSprite(500, 300, 400, 80, 1280, 720), false,
           "large center HUD panels are not mistaken for the reticle");
    expect(AimFeedback::IsReticleIconName("crosshair", "Crosshairs"), true,
           "Portal 2 weapon crosshair icon is recognized by its Source name");
    expect(AimFeedback::IsReticleIconName("portal_left", "hud/portal_crosshairs"), true,
           "portal-status texture is recognized by its Source material name");
    expect(AimFeedback::IsReticleIconName("crosshair", "sprites/qi_center"), true,
           "quick-info center icon remains eligible when used by Portal 2");
    expect(AimFeedback::IsReticleIconName("qi_center", "sprites/other"), true,
           "QuickInfo short name remains eligible when texture filename differs");
    expect(AimFeedback::IsReticleIconName("health", "sprites/health"), false,
           "unrelated centered Source HUD icon cannot be moved with the reticle");
    expect(AimFeedback::IsReticleIconName("", ""), false,
           "unreadable Source icon identity is not treated as a reticle");
    expect(AimFeedback::IsPortalStatusIconName("portal_left", "hud/portal_crosshairs"), true,
           "portal HUD texture is tracked separately from the weapon crosshair");
    expect(AimFeedback::IsPortalStatusIconName("quickinfo", "sprites/qi_center"), true,
           "QuickInfo center texture is tracked as a possible status route");
    expect(AimFeedback::IsPortalStatusIconName("crosshair", "Crosshairs"), false,
           "ordinary weapon crosshair is not mistaken for portal status");
    const auto atlasRect = AimFeedback::SourceHudAtlasRect(
        {0.5f / 256.0f, 0.5f / 256.0f, 43.5f / 256.0f, 63.5f / 256.0f},
        0, 44, 0, 64, 256, 256, 44, 64);
    expect(atlasRect.has_value(), true,
           "original Portal HUD subrectangle is accepted for direct eye rendering");
    if (atlasRect) {
        expectNear(atlasRect->x0, 0.0f, "atlas left texel is preserved");
        expectNear(atlasRect->y0, 0.0f, "atlas top texel is preserved");
        expectNear(atlasRect->x1, 43.0f, "atlas right texel is preserved");
        expectNear(atlasRect->y1, 63.0f, "atlas bottom texel is preserved");
    }
    expect(AimFeedback::SourceHudAtlasRect(
        {0.5f / 256.0f, 0.5f / 256.0f, 43.5f / 256.0f, 63.5f / 256.0f},
        0, 44, 0, 64, 256, 256, 44, 65).has_value(), false,
        "unexpected HUD sprite dimensions reject an unverified Source layout");
    expect(AimFeedback::SourceHudAtlasRect(
        {0.4f, 0.5f / 256.0f, 43.5f / 256.0f, 63.5f / 256.0f},
        0, 44, 0, 64, 256, 256, 44, 64).has_value(), false,
        "inconsistent texture coordinates cannot sample the wrong portal icon");
    const Portal2MaterialAbi::Probe queuedContext{
        0x50000000u, 0x6A4466CAu, 0x14D000u,
        0x5009BEF4u, 0x50027710u, 0x50025190u, 0x50027C40u};
    expect(Portal2MaterialAbi::Classify(queuedContext) == Portal2MaterialAbi::Kind::Queued,
           true, "verified queued context permits the stereo atlas draw");
    const Portal2MaterialAbi::Probe immediateContext{
        0x50000000u, 0x6A4466CAu, 0x14D000u,
        0x5009ED4Cu, 0x5002D8B0u, 0x5002CAF0u, 0x5002A510u};
    expect(Portal2MaterialAbi::Classify(immediateContext) == Portal2MaterialAbi::Kind::Immediate,
           true, "verified immediate context permits the stereo atlas draw");
    auto wrongViewportSlot = queuedContext;
    wrongViewportSlot.getViewport = 0x50016980u;
    expect(Portal2MaterialAbi::Classify(wrongViewportSlot) == Portal2MaterialAbi::Kind::Unsupported,
           true, "one-argument slot 40 cannot be mistaken for four-output GetViewport");
    auto changedEngineBuild = queuedContext;
    changedEngineBuild.timestamp = 0x6A4466CBu;
    expect(Portal2MaterialAbi::Classify(changedEngineBuild) == Portal2MaterialAbi::Kind::Unsupported,
           true, "unknown material-system build disables direct atlas rendering");
    const Portal2MaterialAbi::Probe aakQueuedContext{
        0x50000000u, 0x65D40926u, 0x14C000u,
        0x50099E2Cu, 0x500274F0u, 0x50024F70u, 0x50027A20u};
    expect(Portal2MaterialAbi::Classify(aakQueuedContext) == Portal2MaterialAbi::Kind::Queued,
           true, "Alive & Kicking queued context permits the stereo atlas draw");
    const Portal2MaterialAbi::Probe aakImmediateContext{
        0x50000000u, 0x65D40926u, 0x14C000u,
        0x5009CC84u, 0x5002D560u, 0x5002C7A0u, 0x5002A1E0u};
    expect(Portal2MaterialAbi::Classify(aakImmediateContext) == Portal2MaterialAbi::Kind::Immediate,
           true, "Alive & Kicking immediate context permits the stereo atlas draw");
    auto crossedBuild = aakQueuedContext;
    crossedBuild.vtable = 0x5009BEF4u;
    crossedBuild.viewport = 0x50027710u;
    crossedBuild.getViewport = 0x50025190u;
    crossedBuild.drawScreenSpaceRectangle = 0x50027C40u;
    expect(Portal2MaterialAbi::Classify(crossedBuild) == Portal2MaterialAbi::Kind::Unsupported,
           true, "Portal 2 slot addresses are not accepted in the Alive & Kicking build");
    const Portal2MaterialAbi::Probe melQueuedContext{
        0x50000000u, 0x603E2D60u, 0x14C000u,
        0x5009AE84u, 0x50027730u, 0x500251B0u, 0x50027C60u};
    expect(Portal2MaterialAbi::Classify(melQueuedContext) == Portal2MaterialAbi::Kind::Queued,
           true, "Portal Stories: Mel queued context permits the stereo atlas draw");
    const Portal2MaterialAbi::Probe melImmediateContext{
        0x50000000u, 0x603E2D60u, 0x14C000u,
        0x5009DCDCu, 0x5002D840u, 0x5002CA80u, 0x5002A430u};
    expect(Portal2MaterialAbi::Classify(melImmediateContext) == Portal2MaterialAbi::Kind::Immediate,
           true, "Portal Stories: Mel immediate context permits the stereo atlas draw");
    auto melWithAakSlots = aakQueuedContext;
    melWithAakSlots.timestamp = melQueuedContext.timestamp;
    expect(Portal2MaterialAbi::Classify(melWithAakSlots) == Portal2MaterialAbi::Kind::Unsupported,
           true, "Alive & Kicking slot addresses are not accepted in the Mel build");
    const Portal2MaterialAbi::Probe twtmQueuedContext{
        0x50000000u, 0x53BDC87Fu, 0x14C000u,
        0x5009AE3Cu, 0x50027620u, 0x500250A0u, 0x50027B50u};
    expect(Portal2MaterialAbi::Classify(twtmQueuedContext) == Portal2MaterialAbi::Kind::Queued,
           true, "Thinking with Time Machine queued context permits the stereo atlas draw");
    const Portal2MaterialAbi::Probe twtmImmediateContext{
        0x50000000u, 0x53BDC87Fu, 0x14C000u,
        0x5009DC94u, 0x5002D7D0u, 0x5002CA10u, 0x5002A320u};
    expect(Portal2MaterialAbi::Classify(twtmImmediateContext) == Portal2MaterialAbi::Kind::Immediate,
           true, "Thinking with Time Machine immediate context permits the stereo atlas draw");
    auto twtmWithMelSlots = melQueuedContext;
    twtmWithMelSlots.timestamp = twtmQueuedContext.timestamp;
    expect(Portal2MaterialAbi::Classify(twtmWithMelSlots) == Portal2MaterialAbi::Kind::Unsupported,
           true, "Mel slot addresses are not accepted in the Time Machine build");
    const auto stereoReticle = AimFeedback::ProjectReticleSpriteToEye(
        Vector{10, 0, 0}, Vector{0, 0.1f, 0}, eyeForward, eyeRight, eyeUp,
        90.0f, 1.0f, 1000, 1000, 612, 318, 56, 84, 1280, 720);
    expect(stereoReticle.has_value(), true,
           "native center HUD icon can be repositioned for one eye");
    if (stereoReticle) {
        expectInt(stereoReticle->x, 477,
               "left-eye reticle follows the projected point in the eye target");
        expectInt(stereoReticle->y, 458,
               "left-eye reticle uses eye-target coordinates");
    }
    const auto nativeWindowReticle = AimFeedback::ProjectReticleSpriteToEye(
        Vector{10, 0, 0}, Vector{0, 0, 0}, eyeForward, eyeRight, eyeUp,
        90.0f, 1.0f, 2528, 2704, 612, 318, 56, 84, 1280, 720);
    expect(nativeWindowReticle.has_value(), true,
           "eye-size and window-size mismatch still projects the native reticle");
    if (nativeWindowReticle) {
        expectInt(nativeWindowReticle->x, 1236,
               "eye-center hit moves the native reticle to eye-target center X");
        expectInt(nativeWindowReticle->y, 1310,
               "eye-center hit moves the native reticle to eye-target center Y");
    }
    const auto eyeCanvasReticle = AimFeedback::ProjectReticleSpriteToEye(
        Vector{10, 0, 0}, Vector{0, 0, 0}, eyeForward, eyeRight, eyeUp,
        90.0f, 1.0f, 2528, 2704, 1236, 1310, 56, 84, 1280, 720);
    expect(eyeCanvasReticle.has_value(), true,
           "eye-sized Source HUD layout does not get rejected as an unrelated icon");
    if (eyeCanvasReticle) {
        expectInt(eyeCanvasReticle->x, 1236, "eye-sized source keeps its original center offset X");
        expectInt(eyeCanvasReticle->y, 1310, "eye-sized source keeps its original center offset Y");
    }
    TestReticleCanvas nativeCanvas;
    expectNear(NativeReticle::DistanceScale(true, 43.2f, 43.2f), 1.0f,
               "near targets retain the original readable reticle size");
    expectNear(NativeReticle::DistanceScale(true, 237.6f, 43.2f), 0.9f,
               "mid-distance reticle shrinks gently rather than inverse-distance disappearing");
    expectNear(NativeReticle::DistanceScale(true, 43200.0f, 43.2f), 0.8f,
               "distant targets cannot shrink the native portal status below eighty percent");
    expectNear(NativeReticle::DistanceScale(false, 432.0f, 43.2f), 1.0f,
               "disabled scaling keeps fixed reticle size");
    expectNear(NativeReticle::DistanceScale(true, -1.0f, 43.2f), 1.0f,
               "invalid target distance preserves fixed size");
    expectNear(NativeReticle::DistanceScale(true, 432.0f, 0.0f), 1.0f,
               "invalid world scale cannot divide by zero");
    expectNear(NativeReticle::DistanceScale(true, std::numeric_limits<float>::quiet_NaN(), 43.2f),
               1.0f, "nonfinite distance cannot corrupt native geometry");
    const auto scaledReticle = NativeReticle::ScaleLayout({1236, 1310}, {1264.0f, 1352.0f}, 56, 84, 0.8f);
    expect(scaledReticle.has_value(), true, "native reticle layout supports bounded distance scaling");
    if (scaledReticle) {
        expectInt(scaledReticle->position.x, 1242, "reticle scales toward its projected hit, not its own corner");
        expectInt(scaledReticle->position.y, 1318, "scaled reticle stays at the hit vertically");
        expectInt(scaledReticle->width, 45, "native sprite width scales without changing atlas UVs");
        expectInt(scaledReticle->height, 67, "native sprite height scales without changing aspect");
    }
    const auto fixedReticle = NativeReticle::ScaleLayout({1236, 1310}, {1264.0f, 1352.0f}, 56, 84, 1.0f);
    expect(fixedReticle.has_value(), true, "fixed-size rollback keeps original native layout");
    if (fixedReticle) {
        expectInt(fixedReticle->position.x, 1236, "fixed-size native sprite position unchanged");
        expectInt(fixedReticle->width, 56, "fixed-size native sprite dimensions unchanged");
    }
    expect(NativeReticle::ScaleLayout({1236, 1310}, {1264, 1352}, 56, 84, 0.0f).has_value(), false,
           "invalid reticle scale cannot send zero-sized geometry to Source");
    expect(NativeReticle::ScaleLayout({1236, 1310}, {1264, 1352}, INT_MAX, 84, 0.8f).has_value(), false,
           "unrelated oversized HUD texture cannot overflow scaled sprite dimensions");
    {
        NativeReticle::ClipScope<TestReticleCanvas> scope(nativeCanvas,
            nativeCanvas.rect, {0, 0, 2528, 2704});
        expect(nativeCanvas.rect.Contains(1236, 1310, 56, 84), true,
               "native Source reticle is not clipped to the desktop panel");
    }
    expect(nativeCanvas.rect.Contains(1236, 1310, 56, 84), false,
           "reticle scope restores the native clip for captions and other HUD panels");
    expectInt(nativeCanvas.rect.right, 1280, "original HUD clip width restored");
    expectInt(nativeCanvas.rect.bottom, 720, "original HUD clip height restored");
    const auto translatedReticle = NativeReticle::SurfacePosition({1236, 1310}, 15, -7);
    expect(translatedReticle.has_value(), true, "native panel translation can be removed safely");
    if (translatedReticle) {
        expectInt(translatedReticle->x, 1221, "native Surface adds X translation only once");
        expectInt(translatedReticle->y, 1317, "native Surface adds Y translation only once");
    }
    expect(NativeReticle::SurfacePosition({INT_MAX, 0}, -1, 0).has_value(), false,
           "native Surface coordinate rebasing cannot overflow");
    const NativeReticle::SurfaceProbe knownSurface{
        0x50000000, 0x6A4466CE, 0x198000, 0x500C4ED4, 0x5000AA10, 0x5000B8C0};
    expect(NativeReticle::Supported(knownSurface), true,
           "installed Source surface ABI allows the scoped native reticle route");
    auto changedSurface = knownSurface;
    ++changedSurface.timestamp;
    expect(NativeReticle::Supported(changedSurface), false,
           "unknown Source surface build must not use internal clipping calls");
    changedSurface = knownSurface;
    changedSurface.drawTexturedSubRect = 0x5000AB40;
    expect(NativeReticle::Supported(changedSurface), false,
           "different texture-draw ABI cannot use the native reticle fix");
    const NativeReticle::SurfaceProbe aakSurface{
        0x50000000, 0x65D4091C, 0x197000, 0x500C4ED4, 0x5000A950, 0x5000B7B0};
    expect(NativeReticle::Match(aakSurface) == &NativeReticle::kSurfaceBuilds[1], true,
           "Alive & Kicking surface build selects its own clip rect global");
    changedSurface = aakSurface;
    changedSurface.drawTexturedSubRect = 0x5000AA10;
    expect(NativeReticle::Supported(changedSurface), false,
           "Portal 2 slot address is not accepted in the Alive & Kicking surface build");
    const NativeReticle::SurfaceProbe melSurface{
        0x50000000, 0x603E2D75, 0x197000, 0x500C4ED4, 0x5000A8C0, 0x5000B720};
    expect(NativeReticle::Match(melSurface) == &NativeReticle::kSurfaceBuilds[2], true,
           "Portal Stories: Mel surface build selects its own clip rect global");
    changedSurface = melSurface;
    changedSurface.drawTexturedSubRect = 0x5000A950;
    expect(NativeReticle::Supported(changedSurface), false,
           "Alive & Kicking slot address is not accepted in the Mel surface build");
    const NativeReticle::SurfaceProbe twtmSurface{
        0x50000000, 0x53E291D8, 0x197000, 0x500C4ED4, 0x5000A940, 0x5000B7A0};
    expect(NativeReticle::Match(twtmSurface) == &NativeReticle::kSurfaceBuilds[3], true,
           "Thinking with Time Machine surface build is accepted");
    changedSurface = twtmSurface;
    changedSurface.getScreenSize = 0x5000B720;
    expect(NativeReticle::Supported(changedSurface), false,
           "Mel slot address is not accepted in the Time Machine surface build");
    expect(AimFeedback::ClassifyReticleCanvas(1078, 1255, 56, 84, 1280, 720) ==
               AimFeedback::ReticleCanvasPosition::OutsideY, true,
           "eye-sized reticle below the reported Source canvas is diagnosed separately");
    expect(AimFeedback::ClassifyReticleCanvas(1799, 25, 56, 84, 1280, 720) ==
               AimFeedback::ReticleCanvasPosition::OutsideX, true,
           "reticle beside the reported Source canvas is diagnosed separately");
    expect(AimFeedback::ClassifyReticleCanvas(1236, 1310, 56, 84, 2528, 2704) ==
               AimFeedback::ReticleCanvasPosition::Inside, true,
           "eye-sized canvas accepts the projected center reticle");
    expect(AimFeedback::ClassifyReticleCanvas(1236, 1310, 56, 84, 0, 2704) ==
               AimFeedback::ReticleCanvasPosition::Invalid, true,
           "invalid reported VGUI size is not mistaken for clipping");
    expect(AimFeedback::ProjectReticleSpriteToEye(
        Vector{10, 0, 0}, Vector{0, 0, 0}, eyeForward, eyeRight, eyeUp,
        90.0f, 1.0f, 1000, 1000, 10, 10, 56, 84, 1280, 720).has_value(), false,
        "unrelated native HUD texture cannot be moved to the controller hit");
    const auto projectedCrosshair = AimFeedback::ProjectedCrosshairPosition(
        false, 711.811584f, 1847.891113f, 612, 318, 1280, 720, 2528, 2704);
    expect(projectedCrosshair.has_value(), true,
           "on-screen controller aim produces a crosshair position");
    if (projectedCrosshair) {
        expectInt(projectedCrosshair->x, 683,
               "crosshair projection preserves the Source sprite offset");
        expectInt(projectedCrosshair->y, 1805,
               "crosshair projection uses the VR viewport height");
    }
    const auto croppedCrosshair = AimFeedback::ProjectedCrosshairPosition(
        false, 711.811584f, 1847.891113f, 612, 318,
        1280, 720, 2528, 2704, 1280, 720);
    expect(croppedCrosshair.has_value(), true,
           "crosshair remains inside the cropped Source window overlay");
    if (croppedCrosshair) {
        expectInt(croppedCrosshair->x, 332,
               "HUD crosshair X is scaled from the eye target to the cropped window");
        expectInt(croppedCrosshair->y, 450,
               "HUD crosshair Y is scaled from the eye target to the cropped window");
    }
    expect(AimFeedback::ProjectedCrosshairPosition(true, 2141487616.0f, 21570732032.0f,
        612, 318, 1280, 720, 2528, 2704).has_value(), false,
        "clipped Source projection never becomes an overflowing sprite coordinate");
    expect(AimFeedback::ProjectedCrosshairPosition(false,
        std::numeric_limits<float>::quiet_NaN(), 100.0f,
        612, 318, 1280, 720, 2528, 2704).has_value(), false,
        "non-finite crosshair projection is rejected");
    expect(AimFeedback::ProjectedCrosshairPosition(false, 2800.0f, 100.0f,
        612, 318, 1280, 720, 2528, 2704).has_value(), false,
        "crosshair outside the VR viewport is not drawn at a misleading position");

    TrackingSpace::PlayspaceState turning;
    turning.scale = 50.0f;
    const Vector turnHmd{0.4f, 0.2f, 1.2f};
    expectVectorNear(turning.HmdOffsetUnits(turnHmd, 70.0f),
                     {20.0f, 10.0f, 60.0f}, "turn baseline head offset");
    turning.TurnAboutHmd(90.0f, turnHmd, 70.0f);
    expectVectorNear(turning.HmdOffsetUnits(turnHmd, 70.0f),
                     {20.0f, 10.0f, 60.0f}, "first turn holds head pivot");
    expectVectorNear(turning.ControllerOffsetUnits({0.6f, 0.2f, 1.2f}, turnHmd, 70.0f),
                     {20.0f, 20.0f, 60.0f}, "controller rotates around head");
    turning.TurnAboutHmd(90.0f, turnHmd, 70.0f);
    expectVectorNear(turning.HmdOffsetUnits(turnHmd, 70.0f),
                     {20.0f, 10.0f, 60.0f}, "repeated turns hold head pivot");
    turning.Recenter(turnHmd);
    expectVectorNear(turning.HmdOffsetUnits(turnHmd, 70.0f),
                     {0.0f, 0.0f, 0.0f}, "recenter clears turn translation");
    const Vector lastRenderedOffset{12.0f, -8.0f, 5.0f};
    turning.PreserveOffsetOnRecovery({0.8f, -0.3f, 1.1f}, lastRenderedOffset, 70.0f);
    expectVectorNear(turning.HmdOffsetUnits({0.8f, -0.3f, 1.1f}, 70.0f),
                     lastRenderedOffset, "tracking recovery holds last rendered offset");
    turning.Recenter({0.8f, -0.3f, 1.1f});
    expectVectorNear(turning.HmdOffsetUnits({0.8f, -0.3f, 1.1f}, 70.0f),
                     {0.0f, 0.0f, 0.0f}, "recenter clears recovery compensation");
    expectNear(standing.centerMeters.z, 0.0f, "standing recenter keeps floor origin");

    const TrackingSpace::DeviceDirection hmdDirection{true, {1.0f, 0.0f, 0.0f}};
    const TrackingSpace::DeviceDirection leftDirection{true, {0.0f, 1.0f, 0.5f}};
    const TrackingSpace::DeviceDirection rightDirection{true, {-1.0f, 0.0f, 0.0f}};
    const TrackingSpace::DeviceDirection lostDirection{false, {0.0f, -1.0f, 0.0f}};
    expectVectorNear(TrackingSpace::SelectMovementForward(TrackingSpace::MovementDirection::Hmd,
                     hmdDirection, leftDirection, rightDirection), {1.0f, 0.0f, 0.0f},
                     "default HMD movement direction");
    expectVectorNear(TrackingSpace::SelectMovementForward(TrackingSpace::MovementDirection::LeftController,
                     hmdDirection, leftDirection, rightDirection), {0.0f, 1.0f, 0.0f},
                     "left movement ignores pitch");
    expectVectorNear(TrackingSpace::SelectMovementForward(TrackingSpace::MovementDirection::RightController,
                     hmdDirection, leftDirection, rightDirection), {-1.0f, 0.0f, 0.0f},
                     "right controller movement direction");
    expectVectorNear(TrackingSpace::SelectMovementForward(TrackingSpace::MovementDirection::RightController,
                     hmdDirection, lostDirection, rightDirection), {-1.0f, 0.0f, 0.0f},
                     "right direction does not require left controller");
    expectVectorNear(TrackingSpace::SelectMovementForward(TrackingSpace::MovementDirection::LeftController,
                     hmdDirection, lostDirection, rightDirection), {1.0f, 0.0f, 0.0f},
                     "lost left controller falls back to HMD");
    expectVectorNear(TrackingSpace::SelectMovementForward(TrackingSpace::MovementDirection::RightController,
                     hmdDirection, leftDirection, {true, {0.001f, 0.0f, 1.0f}}),
                     {1.0f, 0.0f, 0.0f}, "near vertical controller falls back");
    expectVectorNear(TrackingSpace::SelectMovementForward(TrackingSpace::MovementDirection::LeftController,
                     hmdDirection, leftDirection, lostDirection), {0.0f, 1.0f, 0.0f},
                     "left controller reconnect uses fresh pose");
    const auto defaultAxes = TrackingSpace::RebaseAnalogToView(0.25f, 0.8f,
                                                               hmdDirection.forward, hmdDirection.forward);
    expectNear(defaultAxes.forward, 0.8f, "HMD forward magnitude unchanged");
    expectNear(defaultAxes.side, 0.25f, "HMD side magnitude unchanged");
    const auto leftAxes = TrackingSpace::RebaseAnalogToView(0.25f, 0.8f,
                                                             leftDirection.forward, hmdDirection.forward);
    expectNear(leftAxes.forward, 0.25f, "left facing stick side becomes forward");
    expectNear(leftAxes.side, -0.8f, "left facing stick forward becomes side");
    const auto rightKeys = TrackingSpace::ButtonsForAxes(0.0f, 100.0f);
    expect(rightKeys.right && !rightKeys.left && !rightKeys.forward && !rightKeys.back, true,
           "positive sidemove is the move-right key");
    const auto leftKeys = TrackingSpace::ButtonsForAxes(0.0f, -100.0f);
    expect(leftKeys.left && !leftKeys.right, true, "negative sidemove is the move-left key");
    const auto backLeftKeys = TrackingSpace::ButtonsForAxes(-50.0f, -1.0f);
    expect(backLeftKeys.back && backLeftKeys.left && !backLeftKeys.forward && !backLeftKeys.right, true,
           "diagonal axes hold both keys");
    const auto idleKeys = TrackingSpace::ButtonsForAxes(0.0f, 0.0f);
    expect(idleKeys.forward || idleKeys.back || idleKeys.left || idleKeys.right, false,
           "zero axes hold no movement key");

    DigitalButtonState attack;
    expectCommand(attack.HeldCommand(true, false, false, "+attack", "-attack"), nullptr, "released to released");
    expectCommand(attack.HeldCommand(true, true, true, "+attack", "-attack"), "+attack", "released to pressed");
    expectCommand(attack.HeldCommand(true, false, true, "+attack", "-attack"), nullptr, "pressed to pressed");
    expectCommand(attack.HeldCommand(true, true, false, "+attack", "-attack"), "-attack", "pressed to released");
    expectCommand(attack.HeldCommand(true, false, false, "+attack", "-attack"), nullptr, "released stays released");
    expectCommand(attack.HeldCommand(true, true, true, "+attack", "-attack"), "+attack", "press before tracking loss");
    expectCommand(attack.HeldCommand(false, false, false, "+attack", "-attack"), "-attack", "inactive action releases held command");
    expectCommand(attack.HeldCommand(false, false, false, "+attack", "-attack"), nullptr, "inactive action does not repeat release");

    // The co-op gesture button sends what Portal 2's gesture key sends: the wheel opens on the
    // press and the gesture happens on the release, so every press must see its release.
    using namespace CoopGesture;
    expectText(kPressCommand, "+mouse_menu_taunt", "gesture press is the game's gesture key command");
    expectText(kReleaseCommand, "-mouse_menu_taunt", "gesture release closes the same wheel");
    DigitalButtonState gesture;
    expectCommand(gesture.HeldCommand(true, true, true, kPressCommand, kReleaseCommand), kPressCommand, "gesture tap press");
    expectCommand(gesture.HeldCommand(true, false, true, kPressCommand, kReleaseCommand), nullptr, "gesture hold sends nothing more");
    expectCommand(gesture.HeldCommand(true, true, false, kPressCommand, kReleaseCommand), kReleaseCommand, "gesture tap release");
    expectCommand(gesture.HeldCommand(true, true, true, kPressCommand, kReleaseCommand), kPressCommand, "gesture held when a menu opens");
    // ReleaseHeldActions passes an empty press command: only the release can come out.
    expectCommand(gesture.HeldCommand(false, false, false, "", kReleaseCommand), kReleaseCommand, "menu closes the open wheel");
    expectCommand(gesture.HeldCommand(true, true, false, kPressCommand, kReleaseCommand), nullptr,
                  "letting go after the menu does not send a second release");

    expect(DigitalButtonState::PressEdge(true, false, false), false, "one shot released");
    expect(DigitalButtonState::PressEdge(true, true, true), true, "one shot press");
    expect(DigitalButtonState::PressEdge(true, false, true), false, "one shot hold");
    expect(DigitalButtonState::PressEdge(true, true, false), false, "one shot release");
    expect(DigitalButtonState::PressEdge(false, true, true), false, "inactive one shot");

    expect(IsUsableTrackedDeviceIndex(0, 64, 0xffffffffu), true, "HMD index is in range");
    expect(IsUsableTrackedDeviceIndex(63, 64, 0xffffffffu), true, "last tracked index is in range");
    expect(IsUsableTrackedDeviceIndex(64, 64, 0xffffffffu), false, "out of range tracked index");
    expect(IsUsableTrackedDeviceIndex(0xffffffffu, 64, 0xffffffffu), false, "invalid controller role index");

    const uint8_t image[] = { 0x11, 0x22, 0x33, 0x44 };
    expect(SigScanner::FindPattern(image, sizeof(image), { 0x33, 0x44 }) == 2, true, "signature at image end");
    expect(SigScanner::FindPattern(image, sizeof(image), { 0x33, 0x55 }) == -1, true, "signature mismatch");
    expect(SigScanner::FindPattern(image, sizeof(image), { 0x44, 0x55 }) == -1, true, "no scan beyond image");

    ConfigSnapshot previous;
    previous.turnSpeed = 0.3f;
    previous.antiAliasing = 4;
    std::istringstream malformed("TurnSpeed=bogus\nVRScale=0\nIPDScale=nan\nAimMode=9\nAntiAliasing=3\nSnapTurning=maybe\nLeftHanded=true\n");
    const auto parsed = ParseConfig(malformed, previous);
    expect(parsed.value.turnSpeed == 0.3f, true, "bad turn speed preserves previous");
    expect(parsed.value.vrScale == 43.2f, true, "out of range scale preserves previous");
    expect(parsed.value.ipdScale == 1.0f, true, "nonfinite IPD preserves previous");
    expect(parsed.value.aimMode == 2, true, "bad aim mode preserves previous");
    expect(parsed.value.antiAliasing == 4, true, "unsupported AA preserves previous");
    expect(parsed.value.snapTurning == false, true, "bad boolean preserves previous");
    expect(parsed.value.leftHanded == true, true, "other valid field accepted");
    expect(parsed.errors.size() == 6, true, "all malformed config fields reported");
    std::istringstream good("TurnSpeed = 0.5 # comment\nSnapTurning=true\nAntiAliasing=8\nViewmodelPosCustomOffsetX=-2.5\n");
    const auto valid = ParseConfig(good, previous);
    expect(valid.errors.empty(), true, "valid config has no errors");
    expect(valid.value.turnSpeed == 0.5f, true, "trimmed float accepted");
    expect(valid.value.antiAliasing == 8, true, "valid AA accepted");
    expect(valid.value.viewmodelPosOffset[0] == -2.5f, true, "viewmodel offset accepted");
    std::istringstream modelOptions("ExperimentalViewmodelAlignment=true\n");
    expect(ConfigSnapshot{}.aimFromViewmodelMuzzle, false, "muzzle-origin beam is opt-in");
    std::istringstream muzzleOptions("AimFromViewmodelMuzzle=true\n");
    const auto muzzleConfig = ParseConfig(muzzleOptions, ConfigSnapshot{});
    expect(muzzleConfig.value.aimFromViewmodelMuzzle, true, "muzzle-origin config parses");
    std::istringstream badMuzzleOptions("AimFromViewmodelMuzzle=maybe\n");
    const auto retainedMuzzleConfig = ParseConfig(badMuzzleOptions, muzzleConfig.value);
    expect(retainedMuzzleConfig.value.aimFromViewmodelMuzzle, true,
           "invalid muzzle toggle preserves previous value");
    expect(retainedMuzzleConfig.errors.size() == 1, true, "invalid muzzle toggle is diagnosed");
    const auto modelConfig = ParseConfig(modelOptions, previous);
    expect(modelConfig.value.experimentalViewmodelAlignment, true,
           "viewmodel projection and pose correction require explicit opt-in");
    std::istringstream badModelOptions("ExperimentalViewmodelAlignment=maybe\n");
    const auto retainedModelConfig = ParseConfig(badModelOptions, modelConfig.value);
    expect(retainedModelConfig.value.experimentalViewmodelAlignment, true,
           "invalid viewmodel alignment toggle preserves previous value");
    expectInt(retainedModelConfig.errors.size(), 1,
              "invalid viewmodel alignment toggle is diagnosed");
    std::istringstream trailing("TurnSpeed=0.5junk\nRenderWindow=2\n");
    const auto rejected = ParseConfig(trailing, previous);
    expect(rejected.value.turnSpeed == previous.turnSpeed, true, "trailing numeric garbage rejected");
    expect(rejected.value.renderWindow == previous.renderWindow, true, "invalid render toggle rejected");

    ConfigSnapshot m2Defaults;
    expect(m2Defaults.trackingMode == TrackingSpace::TrackingMode::Seated, true,
           "legacy config defaults to seated tracking");
    expect(m2Defaults.movementDirection == TrackingSpace::MovementDirection::Hmd, true,
           "legacy config defaults to HMD locomotion");
    expectNear(m2Defaults.heightOffsetMeters, 0.0f, "default height offset");
    expectNear(m2Defaults.controllerPitchDegrees, -30.0f, "default controller pitch");
    expect(m2Defaults.roomscaleMode == RoomscaleMotion::Mode::Off, true,
           "roomscale observation defaults off");
    expect(m2Defaults.portalOrientationMode == PortalOrientation::Mode::LegacyYaw, true,
           "portal orientation keeps legacy yaw by default");
    expect(m2Defaults.experimentalHudOverlay, false,
           "unverified HUD overlay is disabled by default");
    expect(m2Defaults.experimentalWorldAimMarker, false,
           "unverified world-space aim marker is disabled by default");
    std::istringstream aimMarkerOption("ExperimentalWorldAimMarker=true\n");
    const auto enabledAimMarker = ParseConfig(aimMarkerOption, m2Defaults);
    expect(enabledAimMarker.value.experimentalWorldAimMarker, true,
           "world-space aim marker accepts explicit opt-in");
    std::istringstream badAimMarker("ExperimentalWorldAimMarker=maybe\n");
    const auto retainedAimMarker = ParseConfig(badAimMarker, enabledAimMarker.value);
    expect(retainedAimMarker.value.experimentalWorldAimMarker, true,
           "invalid world-space aim marker option keeps prior value");
    expect(retainedAimMarker.errors.size() == 1, true,
           "invalid world-space aim marker option is diagnosed");
    std::istringstream hudOptions("ExperimentalHUDOverlay=true\nHUDDistanceMeters=1.6\n"
                                  "HUDWidthMeters=1.4\nHUDVerticalOffsetMeters=-0.25\n");
    const auto hudConfig = ParseConfig(hudOptions, m2Defaults);
    expect(hudConfig.errors.empty(), true, "bounded experimental HUD settings parse");
    expect(hudConfig.value.experimentalHudOverlay, true, "HUD overlay requires explicit opt-in");
    expectNear(hudConfig.value.hudDistanceMeters, 1.6f, "HUD distance parsed");
    expectNear(hudConfig.value.hudWidthMeters, 1.4f, "HUD width parsed");
    expectNear(hudConfig.value.hudVerticalOffsetMeters, -0.25f, "HUD vertical offset parsed");
    std::istringstream hudBad("ExperimentalHUDOverlay=maybe\nHUDDistanceMeters=0\n"
                              "HUDWidthMeters=10\nHUDVerticalOffsetMeters=nan\n");
    const auto hudFallback = ParseConfig(hudBad, hudConfig.value);
    expect(hudFallback.errors.size() == 4, true, "invalid HUD fields are all diagnosed");
    expect(hudFallback.value.experimentalHudOverlay, true,
           "invalid HUD toggle retains prior valid value");
    expectNear(hudFallback.value.hudDistanceMeters, 1.6f, "invalid HUD distance retains prior");
    expectNear(hudFallback.value.hudWidthMeters, 1.4f, "invalid HUD width retains prior");
    expectNear(hudFallback.value.hudVerticalOffsetMeters, -0.25f,
               "invalid HUD vertical offset retains prior");
    expect(m2Defaults.experimentalPortalShotHaptics, false,
           "unverified portal-shot haptics default off");
    std::istringstream hapticOptions("ExperimentalPortalShotHaptics=true\n"
                                    "PortalShotHapticAmplitude=0.6\n"
                                    "PortalShotHapticDurationSeconds=0.08\n");
    const auto hapticConfig = ParseConfig(hapticOptions, m2Defaults);
    expect(hapticConfig.errors.empty(), true, "bounded portal-shot haptic settings parse");
    expect(hapticConfig.value.experimentalPortalShotHaptics, true,
           "haptic output requires explicit opt-in");
    expectNear(hapticConfig.value.portalShotHapticAmplitude, 0.6f, "haptic amplitude parsed");
    expectNear(hapticConfig.value.portalShotHapticDurationSeconds, 0.08f,
               "haptic duration parsed");
    std::istringstream hapticBad("ExperimentalPortalShotHaptics=maybe\n"
                                "PortalShotHapticAmplitude=1.2\n"
                                "PortalShotHapticDurationSeconds=nan\n");
    const auto hapticFallback = ParseConfig(hapticBad, hapticConfig.value);
    expect(hapticFallback.errors.size() == 3, true, "invalid haptic fields are diagnosed");
    expect(hapticFallback.value.experimentalPortalShotHaptics, true,
           "invalid haptic toggle retains prior value");
    expectNear(hapticFallback.value.portalShotHapticAmplitude, 0.6f,
               "out-of-range amplitude retains prior value");
    expectNear(hapticFallback.value.portalShotHapticDurationSeconds, 0.08f,
               "nonfinite duration retains prior value");

    Haptics::ShotGate shotGate;
    const auto shotStart = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1);
    expect(shotGate.Queue(shotStart), true, "first shot queues one pulse");
    expect(shotGate.Queue(shotStart + std::chrono::milliseconds(20)), false,
           "duplicate callback cannot queue a second pending pulse");
    expect(shotGate.Consume(), true, "queued shot is delivered once");
    expect(shotGate.Consume(), false, "consumed shot cannot be delivered twice");
    expect(shotGate.Queue(shotStart + std::chrono::milliseconds(50)), false,
           "repeat shot inside 100 ms cooldown is suppressed");
    expect(shotGate.Queue(shotStart + std::chrono::milliseconds(100)), true,
           "shot at cooldown boundary is accepted");
    shotGate.Clear();
    expect(shotGate.Consume(), false, "menu or tracking loss discards pending shot");
    expect(shotGate.Queue(shotStart + std::chrono::milliseconds(101)), true,
           "discarded shot cannot suppress the first valid shot after recovery");
    shotGate.Clear();
    expect(shotGate.Queue(shotStart + std::chrono::milliseconds(200)), true,
           "new shot after discarded event and cooldown is accepted");
    Haptics::ShotGate delayedShots;
    delayedShots.Queue(shotStart);
    expect(delayedShots.Consume(shotStart + std::chrono::milliseconds(500)), true,
           "delayed first shot may deliver after a stalled frame");
    delayedShots.Queue(shotStart + std::chrono::milliseconds(501));
    expect(delayedShots.Consume(shotStart + std::chrono::milliseconds(501)), false,
           "a second pulse cannot follow immediately after a delayed pulse");
    expect(Haptics::OutputHand(false) == Haptics::Hand::Right, true,
           "right-handed aiming vibrates physical right hand");
    expect(Haptics::OutputHand(true) == Haptics::Hand::Left, true,
           "left-handed aiming vibrates physical left hand");
    expect(Haptics::CanDeliverShot(true, true, true, true, true, true), true,
           "ready local gameplay delivers a queued haptic shot");
    expect(Haptics::CanDeliverShot(false, true, true, true, true, true), false,
           "disabled haptics never reach OpenVR");
    expect(Haptics::CanDeliverShot(true, false, true, true, true, true), false,
           "failed action update drops pending haptics");
    expect(Haptics::CanDeliverShot(true, true, false, true, true, true), false,
           "menu focus drops pending haptics");
    expect(Haptics::CanDeliverShot(true, true, true, false, true, true), false,
           "invalid tracking drops pending haptics");
    expect(Haptics::CanDeliverShot(true, true, true, true, false, true), false,
           "disconnected firing controller drops pending haptics");
    expect(Haptics::CanDeliverShot(true, true, true, true, true, false), false,
           "missing output action drops pending haptics");
    expect(Haptics::IsLocalShot(1, 1), true,
           "local portal-gun owner qualifies as shot source");
    expect(Haptics::IsLocalShot(1, 2), false,
           "another player's portal gun cannot vibrate the local hand");
    expect(Haptics::IsLocalShot(0, 0), false,
           "missing local player cannot qualify as shot source");
    expect(Haptics::IsLocalShot(1, -1), false,
           "weapon without a resolved owner cannot qualify as shot source");

    expect(m2Defaults.haptics && m2Defaults.hapticsNativeRumble &&
           m2Defaults.hapticsHeldObject && m2Defaults.hapticsButtons, true,
           "game haptics default on");
    expectNear(m2Defaults.hapticsIntensity, 1.0f, "game haptics default full intensity");
    std::istringstream gameHapticOptions("Haptics=false\nHapticsIntensity=0.5\n"
                                         "HapticsNativeRumble=false\nHapticsHeldObject=false\n"
                                         "HapticsButtons=false\n");
    const auto gameHaptics = ParseConfig(gameHapticOptions, m2Defaults);
    expect(gameHaptics.errors.empty(), true, "game haptic settings parse");
    expect(gameHaptics.value.haptics || gameHaptics.value.hapticsNativeRumble ||
           gameHaptics.value.hapticsHeldObject || gameHaptics.value.hapticsButtons, false,
           "game haptic toggles parse");
    expectNear(gameHaptics.value.hapticsIntensity, 0.5f, "game haptic intensity parsed");
    expect(m2Defaults.heldObjectLog && m2Defaults.laserCubeAimAssist && m2Defaults.heldObjectAnchor &&
           !m2Defaults.heldObjectColumn, true, "held object option defaults");
    std::istringstream heldOptions("HeldObjectLog=false\nLaserCubeAimAssist=false\n"
                                   "HeldObjectAnchor=false\nHeldObjectColumn=true\n");
    const auto heldConfig = ParseConfig(heldOptions, m2Defaults);
    expect(heldConfig.errors.empty(), true, "held object settings parse");
    expect(heldConfig.value.heldObjectLog || heldConfig.value.laserCubeAimAssist ||
           heldConfig.value.heldObjectAnchor || !heldConfig.value.heldObjectColumn, false,
           "held object toggles parse");
    expect(m2Defaults.controllerAimedUse, true, "use is aimed with the gun by default");
    std::istringstream useOptions("ControllerAimedUse=false\n");
    expect(ParseConfig(useOptions, m2Defaults).value.controllerAimedUse, false,
           "head-aimed use can be restored");
    // In-world menu: game data.
    expect(m2Defaults.worldMenu, true, "the pause menu hangs in the world by default");
    expectInt(VrMenuData::ChapterOfMap("sp_a4_laser_platform"), 8, "a campaign map knows its chapter");
    expectInt(VrMenuData::ChapterOfMap("sp_a2_bts3"), 5, "chapter 5 starts at the third backstage map");
    expectInt(VrMenuData::ChapterOfMap("mp_coop_lobby_3"), 0, "maps outside the campaign have no chapter");
    const auto &aak = GameProfile::kAliveAndKicking;
    expectInt(VrMenuData::ChapterOfMap("sp_a51_chamb02", aak), 1, "Alive & Kicking chamber 02 is in chapter 1");
    expectInt(VrMenuData::ChapterOfMap("sp_a52_chamb12", aak), 4, "Alive & Kicking chapter 4 runs to chamber 12");
    expectInt(VrMenuData::ChapterOfMap("sp_a54_escape02", aak), 11, "the escape belongs to the last chapter");
    expectInt(VrMenuData::ChapterOfMap("sp_a56_adv13", aak), 0, "advanced chambers have no chapter");
    expectInt(VrMenuData::ChapterOfMap("sp_a2_core", aak), 0, "Portal 2 maps are not Alive & Kicking chapters");
    expectInt(VrMenuData::ChapterOfMap("sp_a50_chamb00"), 0, "Alive & Kicking maps are not Portal 2 chapters");
    expect(&GameProfile::ForClientPath(
               L"C:\\Steam\\steamapps\\common\\Alive and Kicking\\AAK\\bin\\client.dll") == &aak, true,
           "client.dll under the AAK folder selects Alive & Kicking");
    expect(&GameProfile::ForClientPath(
               L"C:\\Steam\\steamapps\\common\\Portal 2\\portal2\\bin\\client.dll") == &GameProfile::kPortal2, true,
           "client.dll under the portal2 folder selects Portal 2");
    expect(&GameProfile::ForClientPath(L"client.dll") == &GameProfile::kPortal2, true,
           "a bare module name falls back to Portal 2");
    const auto &mel = GameProfile::kPortalStoriesMel;
    expect(&GameProfile::ForClientPath(
               L"C:\\Steam\\steamapps\\common\\Portal Stories Mel\\portal_stories\\bin\\client.dll") == &mel, true,
           "client.dll under the portal_stories folder selects Portal Stories: Mel");
    expect(&GameProfile::ForClientPath(
               L"C:\\Steam\\steamapps\\common\\Portal Stories Mel\\portal2\\bin\\client.dll") == &GameProfile::kPortal2,
           true, "Mel's portal2 folder is not Mel's game folder");
    expectInt(VrMenuData::ChapterOfMap("sp_a1_tramride", mel), 1, "Mel starts on the tram in chapter 1");
    expectInt(VrMenuData::ChapterOfMap("st_a2_firestorm", mel), 2, "story mode maps share the chapters");
    expectInt(VrMenuData::ChapterOfMap("sp_a4_factory", mel), 4, "the factory closes Mel's chapter 4");
    expectInt(VrMenuData::ChapterOfMap("st_a4_core_access", mel), 5, "Mel's chapter 5 starts at the core access");
    expectInt(VrMenuData::ChapterOfMap("sp_a5_credits", mel), 5, "the credits close Mel's last chapter");
    expectInt(VrMenuData::ChapterOfMap("sp_a1_intro1", mel), 0, "Portal 2 maps are not Mel chapters");
    expect(std::string(mel.folder) == "portal_stories" && std::string(mel.appId) == "317400" &&
               std::string(mel.gameStrings) == "valve_",
           true, "Mel reads its folder, manifest and valve_ strings");
    expect(GameProfile::kPortal2.gunModel == &GunModels::kPortal2 && aak.gunModel == &GunModels::kAliveAndKicking &&
               mel.gunModel == &GunModels::kPortalStoriesMel,
           true, "each game starts with its own portal gun grip");
    expect(GunModels::Find(1942580893) == &GunModels::kPortalStoriesMel, true,
           "Mel's own portal gun is told apart by its checksum");
    const auto &reloaded = GameProfile::kPortalReloaded;
    expect(&GameProfile::ForClientPath(
               L"C:\\Steam\\steamapps\\common\\Portal Reloaded\\portalreloaded\\bin\\client.dll") == &reloaded, true,
           "client.dll under the portalreloaded folder selects Portal Reloaded");
    expect(&GameProfile::ForClientPath(
               L"C:\\Steam\\steamapps\\common\\Portal Reloaded\\portal2\\bin\\client.dll") == &GameProfile::kPortal2,
           true, "Reloaded's portal2 folder is not Reloaded's game folder");
    expectInt(VrMenuData::ChapterOfMap("sp_a1_pr_map_001", reloaded), 1, "Reloaded's first map is its first entry");
    expectInt(VrMenuData::ChapterOfMap("sp_a1_pr_map_012", reloaded), 12, "Reloaded's finale is its twelfth map");
    expectInt(VrMenuData::ChapterOfMap("mp_coop_pr_cubes", reloaded), 0, "Reloaded's co-op maps are not chapters");
    expectInt(VrMenuData::ChapterOfMap("sp_a1_pr_map_005"), 0, "Reloaded maps are not Portal 2 chapters");
    expect(std::string(reloaded.folder) == "portalreloaded" && std::string(reloaded.appId) == "1255980" &&
               std::string(reloaded.gameStrings) == "Portal Reloaded_" && reloaded.gunModel == &GunModels::kPortal2,
           true, "Reloaded reads its folder, manifest and strings, and holds Portal 2's own gun");
    expect(std::string(reloaded.offHand.press) == "att3" && reloaded.offHand.release == nullptr &&
               std::string(reloaded.primary.press) == "att1" && reloaded.primary.release == nullptr &&
               std::string(reloaded.secondary.press) == "att2" && reloaded.secondary.release == nullptr,
           true, "Reloaded's portal buttons send its own aliases; the off-hand trigger fires the time portal");
    for (const auto *other : {&GameProfile::kPortal2, &aak, &mel})
        expect(std::string(other->primary.press) == "+attack" && std::string(other->primary.release) == "-attack" &&
                   std::string(other->secondary.press) == "+attack2" &&
                   std::string(other->secondary.release) == "-attack2" &&
                   std::string(other->offHand.press) == "+reload" && std::string(other->offHand.release) == "-reload",
               true, "the other games keep Portal 2's own button commands");
    for (const auto *other : {&GameProfile::kPortal2, &aak, &mel, &reloaded})
        expect(std::string(other->use.press) == "+use" && std::string(other->use.release) == "-use" &&
                   std::string(other->jump.press) == "+jump" && std::string(other->jump.release) == "-jump" &&
                   std::string(other->crouch.press) == "+duck" && std::string(other->crouch.release) == "-duck" &&
                   other->extraButton == nullptr && std::string(other->stickUp) == "invprev" &&
                   std::string(other->stickDown) == "invnext",
               true, "use, jump, crouch and the spare buttons keep Portal 2's commands outside Time Machine");
    const auto &twtm = GameProfile::kThinkingWithTimeMachine;
    expect(&GameProfile::ForClientPath(
               L"C:\\Steam\\steamapps\\common\\Thinking with Time Machine\\TWTM\\bin\\client.dll") == &twtm,
           true, "client.dll under the TWTM folder selects Thinking with Time Machine");
    expect(&GameProfile::ForClientPath(
               L"C:\\Steam\\steamapps\\common\\Thinking with Time Machine\\portal2\\bin\\client.dll") ==
               &GameProfile::kPortal2,
           true, "Time Machine's portal2 folder is not its game folder");
    expectInt(VrMenuData::ChapterOfMap("tm_intro_01", twtm), 1, "Time Machine's intro opens its first chapter");
    expectInt(VrMenuData::ChapterOfMap("tm_training_01b", twtm), 1, "the training shares the intro's chapter");
    expectInt(VrMenuData::ChapterOfMap("tm_scene_map-update2", twtm), 2, "the cutscene follows chamber 1");
    expectInt(VrMenuData::ChapterOfMap("tm_map_05a-update2", twtm), 6, "chamber 5 is the sixth chapter");
    expectInt(VrMenuData::ChapterOfMap("tm_map_final", twtm), 10, "the final chamber closes the campaign");
    expectInt(VrMenuData::ChapterOfMap("tm_map_03b"), 0, "Time Machine maps are not Portal 2 chapters");
    expect(std::string(twtm.folder) == "TWTM" && std::string(twtm.appId) == "286080" &&
               std::string(twtm.gameStrings) == "TWTM_" && twtm.gunModel == &GunModels::kPortal2 &&
               twtm.locatorCentre == aak.locatorCentre && twtm.locatorFlags == aak.locatorFlags,
           true, "Time Machine reads its folder, manifest and strings, holds Portal 2's gun and AAK's locator layout");
    expect(std::string(twtm.primary.press) == "+AT1" && std::string(twtm.primary.release) == "-AT1" &&
               std::string(twtm.secondary.press) == "+AT2" && std::string(twtm.secondary.release) == "-AT2" &&
               std::string(twtm.use.press) == "+US" && std::string(twtm.jump.press) == "+JP" &&
               std::string(twtm.crouch.press) == "+CROUCH" && std::string(twtm.crouch.release) == "-CROUCH",
           true, "Time Machine's buttons send its own aliases, so the time machine records them");
    expect(std::string(twtm.offHand.press).find("StartR") != std::string::npos &&
               twtm.offHand.release == nullptr &&
               std::string(twtm.extraButton).find("StartP") != std::string::npos,
           true, "record on the off-hand trigger, play on left X (each also stops; see TestTimeTablet)");
    {
        VrMenu::Texts texts;
        texts.Load(VrMenuData::Strings{}, reloaded);
        expect(texts.chapterTitle[5] == L"MAP 05" && texts.chapterSubtitle[5].empty() &&
                   texts.chapterTitle[12] == L"MAP 12",
               true, "Reloaded's saves are named after its numbered maps");
        VrMenu::Texts portal2;
        portal2.Load(VrMenuData::Strings{}, GameProfile::kPortal2);
        expect(portal2.chapterTitle[3] == L"CHAPTER 3", true, "a chapter with no token keeps the CHAPTER fallback");
        VrMenu::Texts timeMachine;
        timeMachine.Load(VrMenuData::Strings{}, twtm);
        expect(timeMachine.chapterTitle[1] == L"CHAPTER 1" && timeMachine.chapterSubtitle[1].empty() &&
                   timeMachine.chapterTitle[10] == L"CHAPTER 10",
               true, "Time Machine's saves are named after its chambers' chapters");
    }
    const float *portal2Rig = GunModels::kPortal2.shift;
    const float *portal2Turn = GunModels::kPortal2.turn;
    expect(portal2Turn[0] == -4.10f && portal2Turn[1] == -3.56f && portal2Turn[2] == 3.62f &&
               portal2Rig[0] == 0.16f && portal2Rig[1] == 1.20f && portal2Rig[2] == -1.13f, true,
           "Portal 2's portal gun turns its barrel onto the aim line and keeps its muzzle where it was");
    const float *aakRig = GunModels::kAliveAndKicking.shift;
    expect(aakRig[0] == 6.0f + portal2Rig[0] && aakRig[1] == -1.0f + portal2Rig[1] && aakRig[2] == portal2Rig[2] &&
               std::equal(GunModels::kAliveAndKicking.turn, GunModels::kAliveAndKicking.turn + 3, portal2Turn), true,
           "Alive & Kicking's portal gun rig sits 6 units forward and 1 left (against the right axis), barrel as Portal 2's");
    const float *vrGun = GunModels::kVrGunModel.shift;
    expect(vrGun[0] == -7.3f && vrGun[1] == -8.2f && vrGun[2] == 11.35f, true,
           "the HD collection's VR gun model gets the grip matched in the headset");
    expect(GunModels::Find(-1964506577) == &GunModels::kVrGunModel &&
           GunModels::Find(435277794) == &GunModels::kAliveAndKicking &&
           GunModels::Find(-1707162297) == &GunModels::kPortal2 && GunModels::Find(12345) == nullptr,
           true, "gun models are found by their studio checksum");
    expect(&GunModels::Choose(true, -1964506577, GunModels::kAliveAndKicking) == &GunModels::kVrGunModel &&
           &GunModels::Choose(true, 12345, GunModels::kAliveAndKicking) == &GunModels::kAliveAndKicking &&
           &GunModels::Choose(false, -1964506577, GunModels::kPortal2) == &GunModels::kPortal2,
           true, "a known loaded model wins; an unknown or unread one keeps the game's grip");
    // tools/full_gun.py tags the stock checksum with XOR 0x4C4C5546 ("FULL")
    const auto fullTag = [](std::int32_t stock) {
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(stock) ^ 0x4C4C5546u);
    };
    expect(GunModels::Find(fullTag(GunModels::kPortal2.checksum)) == &GunModels::kPortal2Full &&
               GunModels::Find(fullTag(GunModels::kAliveAndKicking.checksum)) == &GunModels::kAliveAndKickingFull,
           true, "the launcher's full guns are found by the tagged stock checksum");
    expect(std::equal(GunModels::kPortal2Full.shift, GunModels::kPortal2Full.shift + 3, GunModels::kPortal2.shift) &&
               std::equal(GunModels::kAliveAndKickingFull.shift, GunModels::kAliveAndKickingFull.shift + 3,
                          GunModels::kAliveAndKicking.shift) &&
               std::equal(GunModels::kPortal2Full.turn, GunModels::kPortal2Full.turn + 3, GunModels::kPortal2.turn) &&
               std::equal(GunModels::kAliveAndKickingFull.turn, GunModels::kAliveAndKickingFull.turn + 3,
                          GunModels::kAliveAndKicking.turn),
           true, "a full gun keeps its stock gun's grip, since it keeps its skeleton and animations");
    expect(FullGunMount::GameRoot("C:\\Steam\\common\\Alive and Kicking\\aak.exe") == "C:\\Steam\\common\\Alive and Kicking" &&
               FullGunMount::GameRoot("D:/Games/Portal 2/portal2.exe") == "D:/Games/Portal 2" &&
               FullGunMount::GameRoot("portal2.exe").empty(),
           true, "the full gun's folder is found beside the game's exe");
    expect(std::string(FullGunMount::kFolder) == "VR\\full_gun" && FullGunMount::kAddSearchPathSlot == 10 &&
               FullGunMount::kAddToHead == 0,
           true, "the DLL mounts the launcher's folder through AddSearchPath, at the head");
    VrMenuData::Strings aakStrings;
    aakStrings.Load("C:\\nowhere\\", aak);
    expectInt(static_cast<int>(aakStrings.Count()), 0, "missing localisation files leave no texts");
    VrMenu::Texts aakTexts;
    aakTexts.Load(aakStrings, aak);
    expect(aakTexts.chapterTitle[11] == L"CHAPTER 11" && aakTexts.chapterSubtitle[11].empty() &&
           aakTexts.profile == &aak, true, "the eleventh chapter has a fallback title");
    expect(VrMenuData::SafeSaveName("1794830356") && VrMenuData::SafeSaveName("autosave01"), true,
           "the game's own save names are accepted");
    expect(VrMenuData::SafeSaveName("a;quit") || VrMenuData::SafeSaveName("a b") || VrMenuData::SafeSaveName(""), false,
           "a save name that is not one plain word never reaches a command");
    expectText(VrMenuData::GameLanguage("\"UserConfig\"\n{\n\t\"language\"\t\t\"italian\"\n}"), "italian",
               "the game language comes from the Steam manifest");
    expectText(VrMenuData::GameLanguage("\"language\" \"../x\""), "english", "an odd language value falls back to English");
    const auto menuTokens = VrMenuData::ParseTokens(L"\"lang\"\n{\n\"PORTAL2_SaveGame\"\t\t\"SAVE \\\"NOW\\\"\"\n// \"x\"\n\"L4D360UI_Back\" \"Back\"\n}");
    expect(menuTokens.count("portal2_savegame") == 1 && menuTokens.at("portal2_savegame") == L"SAVE \"NOW\"" &&
           menuTokens.at("l4d360ui_back") == L"Back", true, "localisation pairs are read with their escapes");
    const auto lineTokens = VrMenuData::ParseTokens(L"\"SP_PRESENCE_TEXT_CH2\" \"Chapter 2\\nTest Chamber 04\"\n");
    expect(lineTokens.count("sp_presence_text_ch2") == 1 &&
           lineTokens.at("sp_presence_text_ch2") == L"Chapter 2\nTest Chamber 04", true,
           "an escaped line break is kept as a line break");
    std::vector<char> saveBytes(20 + 8 + 144 + 80, '\0');
    std::memcpy(saveBytes.data(), "JSAV", 4);
    const std::uint32_t saveTokenBytes = 8;
    std::memcpy(saveBytes.data() + 16, &saveTokenBytes, 4);
    std::memcpy(saveBytes.data() + 28 + 12, "sp_a2_core", 10);
    const char saveComment[] = "sp_a2_core                      125:07";
    std::memcpy(saveBytes.data() + 28 + 144, saveComment, sizeof(saveComment));
    std::string saveMap;
    std::wstring savePlayed;
    expect(VrMenuData::ParseSaveHeader(saveBytes, saveMap, savePlayed) && saveMap == "sp_a2_core" && savePlayed == L"2:05",
           true, "a save file gives its map and time played");
    saveBytes[1] = 'X';
    expect(VrMenuData::ParseSaveHeader(saveBytes, saveMap, savePlayed), false, "a file that is not a save is refused");

    // In-world menu: what the panels show and what a click does.
    using MenuKind = VrMenu::Command::Kind;
    expect(VrSettings::FindItem("ControllerAimedUse") != nullptr && VrSettings::IsMenuKey("ControllerAimedUse"), true,
           "the in-world menu can change the aimed-use setting");
    expect(VrSettings::FindItem("SwapSticks") != nullptr && VrSettings::IsMenuKey("SwapSticks"), true,
           "the menus can swap the sticks");
    expect(ConfigSnapshot{}.swapSticks, false, "sticks are not swapped by default");
    std::istringstream swapOptions("SwapSticks=true\n");
    expect(ParseConfig(swapOptions, ConfigSnapshot{}).value.swapSticks, true, "SwapSticks=true is read");
    ConfigSnapshot menuConfig;
    VrMenu::Model menu;
    menu.Open();
    expectInt(menu.Columns(), 1, "a fresh pause shows the first panel only");
    expect(menu.Click(0, VrMenu::Model::RootResume, 0, -1, menuConfig).kind == MenuKind::Resume, true,
           "the first row returns to the game");
    menu.Click(0, VrMenu::Model::RootOptions, 0, -1, menuConfig);
    expectInt(menu.Columns(), 2, "options open a second panel");
    expectInt(static_cast<int>(menu.Panel(1, menuConfig).rows.size()), 4, "three option groups and the game's own options");
    menu.Click(1, 0, 0, -1, menuConfig);
    expectInt(menu.Columns(), 3, "a group opens its page in the third panel");
    const auto comfort = menu.Panel(2, menuConfig);
    expect(comfort.title == L"COMFORT" && comfort.rows.size() == 4 && comfort.rows[0].value == L"SMOOTH" &&
           comfort.rows[1].label == L"TURN SPEED", true, "smooth turning hides the snap angle");
    const auto menuTurn = menu.Click(2, 0, 0, -1, menuConfig);
    expect(menuTurn.kind == MenuKind::Set && menuTurn.text == "SnapTurning" && menuTurn.value == "true", true,
           "a click on a row changes its setting");
    menuConfig.snapTurning = true;
    expect(menu.Panel(2, menuConfig).rows[1].label == L"SNAP ANGLE", true, "snap turning shows its angle instead");
    const auto menuAngle = menu.Click(2, 1, -1, -1, menuConfig);
    expect(menuAngle.kind == MenuKind::Set && menuAngle.text == "SnapTurnAngle" && menuAngle.value == "30", true,
           "the left stepper goes one step down");
    expect(menu.Hover(2, 1, -1) && !menu.Hover(2, 1, -1), true, "the pointer repaints only when its target changes");
    expectInt(menu.Panel(2, menuConfig).hovered, 1, "the row under the pointer is lit");
    expect(menu.Back().kind == MenuKind::None && menu.Columns() == 2, true, "back closes the page first");
    expect(menu.Back().kind == MenuKind::None && menu.Columns() == 1, true, "then the list");
    expect(menu.Back().kind == MenuKind::Resume, true, "and from the first panel it resumes the game");

    std::vector<VrMenuData::Save> menuSaves;
    for (int i = 0; i < 8; ++i) {
        VrMenuData::Save save;
        save.name = i == 0 ? "autosave" : "17000000" + std::to_string(i);
        save.map = "sp_a4_intro";
        save.autosave = i == 0;
        save.time = 100 - i;
        menuSaves.push_back(save);
    }
    menu.SetSaves(menuSaves);
    menu.Click(0, VrMenu::Model::RootLoad, 0, -1, menuConfig);
    const auto loadList = menu.Panel(1, menuConfig);
    expect(loadList.rows.size() == 5 && loadList.buttons.size() == 2 && loadList.buttons[1] == L"OLDER", true,
           "the load list shows five saves and offers older ones");
    menu.Click(1, 0, 0, -1, menuConfig);
    const auto loadCommand = menu.Click(2, -1, 0, 1, menuConfig);
    expect(loadCommand.kind == MenuKind::Load && loadCommand.text == "autosave", true, "the load button loads the chosen save");
    menu.Click(0, VrMenu::Model::RootSave, 0, -1, menuConfig);
    const auto saveList = menu.Panel(1, menuConfig);
    expect(saveList.rows.size() == 6 && saveList.rows[0].label == L"NEW SAVE", true,
           "the save list starts with a new save and leaves autosaves out");
    expect(menu.Click(1, 0, 0, -1, menuConfig).kind == MenuKind::Save, true, "a new save is one click");
    menu.Click(1, 1, 0, -1, menuConfig);
    const auto overwrite = menu.Click(2, -1, 0, 1, menuConfig);
    expect(overwrite.kind == MenuKind::Save && overwrite.text == "170000001", true, "saving over a game names that game");
    menu.Click(0, VrMenu::Model::RootExit, 0, -1, menuConfig);
    menu.Hover(1, 0, -1);
    expectInt(menu.Panel(1, menuConfig).hovered, -1, "a row that only informs does not light up");
    expect(menu.Click(1, 0, 0, -1, menuConfig).kind == MenuKind::None, true, "and does nothing when clicked");
    expect(menu.Click(1, -1, 0, 1, menuConfig).kind == MenuKind::ExitToMainMenu, true, "leaving asks once, then exits");
    VrMenu::Model cues;
    cues.Open();
    ConfigSnapshot cueConfig;
    cues.Hover(0, VrMenu::Model::RootOptions, -1);
    expect(cues.HoverLive(cueConfig), true, "a row that answers a click gets the focus tick");
    cues.Click(0, VrMenu::Model::RootOptions, 0, -1, cueConfig);
    expect(cues.TakeCue() == VrMenu::Cue::Accept && cues.TakeCue() == VrMenu::Cue::None, true,
           "opening a panel confirms, once");
    cues.Click(1, 0, 0, -1, cueConfig);
    cues.TakeCue();
    cueConfig.snapTurning = true;
    cueConfig.snapTurnAngle = 90.0f;
    expect(cues.Click(2, 1, 1, -1, cueConfig).kind == MenuKind::None && cues.TakeCue() == VrMenu::Cue::Invalid, true,
           "a value already at its end refuses");
    cues.Click(2, 1, -1, -1, cueConfig);
    expect(cues.TakeCue() == VrMenu::Cue::Accept, true, "a changed value confirms");
    cues.Click(2, -1, 0, 0, cueConfig);
    expect(cues.TakeCue() == VrMenu::Cue::Back, true, "the back button sounds like going back");
    cues.Click(1, 0, 0, -1, cueConfig);
    cues.TakeCue();
    cues.Click(1, 0, 0, -1, cueConfig);
    expect(cues.TakeCue() == VrMenu::Cue::Back, true, "closing a page by its own row goes back too");
    cues.Back();
    expect(cues.TakeCue() == VrMenu::Cue::Back, true, "the back press sounds like going back");
    cues.Click(0, VrMenu::Model::RootExit, 0, -1, cueConfig);
    cues.TakeCue();
    cues.Hover(1, 0, -1);
    expect(cues.HoverLive(cueConfig), false, "an information row stays silent under the pointer");
    cues.Click(1, 0, 0, -1, cueConfig);
    expect(cues.TakeCue() == VrMenu::Cue::None, true, "and silent when clicked");
    VrMenuPaint::Panel sheet;
    sheet.rows.resize(3);
    expect(VrMenuPaint::ContentHeight(sheet, 640) < VrMenuPaint::ContentHeight(menu.Panel(0, menuConfig), 640), true,
           "a panel is as tall as its rows");
    const auto hoverStart = std::chrono::steady_clock::time_point{} + std::chrono::seconds(10);
    const auto hoverAt = [&](int milliseconds) { return hoverStart + std::chrono::milliseconds(milliseconds); };
    UseTarget::Hover hover;
    expect(hover.Active(hoverAt(0)), false, "no use target before the first report");
    expect(hover.Observe(0x100, hoverAt(0)), true, "the gun settling on a usable entity ticks");
    expect(hover.Active(hoverAt(20)), true, "the aim line shows the use target");
    expect(hover.Observe(0x100, hoverAt(33)), false, "resting on the target does not tick again");
    expect(hover.Observe(0, hoverAt(66)), false, "leaving the target does not tick");
    expect(hover.Active(hoverAt(70)), false, "the aim line drops the target once the gun leaves it");
    expect(hover.Observe(0x100, hoverAt(100)), false, "grazing the edge of the same target stays silent");
    expect(hover.Observe(0x200, hoverAt(140)), true, "a different target ticks");
    expect(hover.Observe(0x300, hoverAt(170)), false, "sweeping across targets does not buzz");
    expect(hover.Observe(0, hoverAt(200)), false, "empty aim after a sweep is silent");
    expect(hover.Observe(0x200, hoverAt(700)), true, "coming back after a real absence ticks again");
    expect(hover.Active(hoverAt(1000)), false, "a target goes stale when reports stop");
    expect(UseTarget::LineColor(true).r == 255 && UseTarget::LineColor(true).b == 0, true,
           "the aim line turns orange on a use target");
    expectInt(UseTarget::LineColor(false).b, 255, "the aim line keeps its blue otherwise");
    {
        const Vector gun{0, 0, 0}, hit{400, 0, 0};
        const auto strands = AimFeedback::BeamStrands(gun, hit, UseTarget::kStrandSpread);
        bool fromGun = true, aroundHit = true;
        for (const auto &[from, to] : strands) {
            fromGun = fromGun && from.x == 0 && from.y == 0 && from.z == 0;
            const float apart = std::sqrt((to.y - hit.y) * (to.y - hit.y) + (to.z - hit.z) * (to.z - hit.z));
            aroundHit = aroundHit && std::fabs(to.x - hit.x) < 0.01f && std::fabs(apart - 1.0f) < 0.01f;
        }
        expect(fromGun && aroundHit, true, "the strands leave the gun together and part by the spread at the hit");
        const auto vertical = AimFeedback::BeamStrands(gun, Vector{0, 0, 200}, UseTarget::kStrandSpread);
        expect(std::isfinite(vertical[0].second.x) && std::isfinite(vertical[2].second.y), true,
               "a beam straight up or down still gets strands");
    }
    expect(Haptics::EventPattern(Haptics::Event::UseHover).count == 1 &&
           Haptics::EventPattern(Haptics::Event::UseHover).pulses[0].amplitude < 0.3f, true,
           "the use-target tick is a single light pulse");
    std::istringstream gameHapticBad("Haptics=on\nHapticsIntensity=1.5\n");
    const auto gameHapticFallback = ParseConfig(gameHapticBad, gameHaptics.value);
    expect(gameHapticFallback.errors.size() == 2, true, "invalid game haptic fields diagnosed");
    expectNear(gameHapticFallback.value.hapticsIntensity, 0.5f,
               "out-of-range intensity retains prior value");

    const auto shot = Haptics::NativeRumblePattern(Haptics::kRumblePortalgunLeft, 0, 0);
    expect(shot.count == 1 && shot.mapped && shot.pulses[0].target == Haptics::Target::GunHand, true,
           "native portal-gun rumble pulses the gun hand once");
    const auto failure = Haptics::NativeRumblePattern(Haptics::kRumblePlacementFailure, 0, 0);
    expect(failure.count == 2 && failure.pulses[1].delaySeconds > 0.0f, true,
           "failed placement is a delayed double pulse");
    expect(Haptics::NativeRumblePattern(Haptics::kRumbleFallLong, 0, 0).pulses[0].target ==
           Haptics::Target::BothHands, true, "landing vibrates both hands");
    expectInt(Haptics::NativeRumblePattern(Haptics::kRumbleStopAll, 0, 0).count, 0,
              "stop-all emits no pulse");
    expectInt(Haptics::NativeRumblePattern(Haptics::kRumbleFallShort, 0, Haptics::kRumbleStop).count, 0,
              "stop flag emits no pulse");
    expectInt(Haptics::NativeRumblePattern(Haptics::kRumbleFallShort, 50, Haptics::kRumbleUpdateScale).count, 0,
              "scale update of a running effect emits no pulse");
    const auto unknown = Haptics::NativeRumblePattern(14, 0, 0);
    expect(unknown.count == 1 && !unknown.mapped, true, "unknown effect gets a generic pulse");
    const auto scaledFall = Haptics::NativeRumblePattern(Haptics::kRumbleFallLong, 50,
                                                     Haptics::kRumbleInitialScale);
    expectNear(scaledFall.pulses[0].amplitude,
               Haptics::NativeRumblePattern(Haptics::kRumbleFallLong, 0, 0).pulses[0].amplitude * 0.5f,
               "initial-scale data scales amplitude");
    const auto bounded = Haptics::ScaledPulse({Haptics::Target::GunHand, 9.0f, 9.0f, 9999.0f, 0.8f}, 2.0f);
    expectNear(bounded.amplitude, 0.8f, "intensity above one is clamped");
    expect(bounded.durationSeconds <= 0.25f && bounded.delaySeconds <= 0.25f &&
           bounded.frequency <= 320.0f, true, "pulse timing is bounded");
    expectNear(Haptics::ScaledPulse({Haptics::Target::GunHand, 0, 0.05f, 100, 0.8f},
               std::numeric_limits<float>::quiet_NaN()).amplitude, 0.0f,
               "nonfinite intensity silences the pulse");

    Haptics::EventQueue gameQueue;
    std::array<Haptics::Pattern, Haptics::EventQueue::kCapacity> drained;
    const auto pickup = Haptics::EventPattern(Haptics::Event::Pickup);
    expect(gameQueue.Push(1, pickup, shotStart), true, "first game event queues");
    expect(gameQueue.Push(1, pickup, shotStart + std::chrono::milliseconds(30)), false,
           "duplicate game event inside 60 ms is dropped");
    expect(gameQueue.Push(2, pickup, shotStart + std::chrono::milliseconds(30)), true,
           "different game event is not suppressed");
    expect(gameQueue.Push(1, pickup, shotStart + std::chrono::milliseconds(60)), true,
           "repeat game event after the window queues");
    expect(gameQueue.Push(3, {}, shotStart), false, "empty pattern never queues");
    expectInt(static_cast<int>(gameQueue.Drain(drained)), 3, "queued game events drain once");
    expectInt(static_cast<int>(gameQueue.Drain(drained)), 0, "drained queue is empty");
    for (int i = 0; i < 20; ++i)
        gameQueue.Push(100 + i, pickup, shotStart + std::chrono::seconds(2));
    expectInt(static_cast<int>(gameQueue.Drain(drained)), static_cast<int>(Haptics::EventQueue::kCapacity),
              "queue overflow is bounded");

    Haptics::HoldTracker hold;
    expect(hold.Poll(shotStart) == Haptics::HoldTracker::Change::None, true,
           "no held object before any grab update");
    hold.Update(shotStart);
    expect(hold.Poll(shotStart + std::chrono::milliseconds(10)) == Haptics::HoldTracker::Change::Pickup, true,
           "first grab update reports pickup");
    hold.Update(shotStart + std::chrono::milliseconds(100));
    expect(hold.Poll(shotStart + std::chrono::milliseconds(200)) == Haptics::HoldTracker::Change::None, true,
           "continuous grab updates keep holding");
    hold.Suspend(shotStart + std::chrono::seconds(5));
    expect(hold.Poll(shotStart + std::chrono::milliseconds(5100)) == Haptics::HoldTracker::Change::None, true,
           "paused game ticks do not report a drop");
    expect(hold.Poll(shotStart + std::chrono::seconds(6)) == Haptics::HoldTracker::Change::Drop, true,
           "missing grab updates report one drop");
    expect(hold.Poll(shotStart + std::chrono::seconds(7)) == Haptics::HoldTracker::Change::None, true,
           "drop is reported once");

    HeldObject::Trace heldTrace;
    expect(heldTrace.Released(shotStart, true), false, "no release without a hold");
    heldTrace.Begin(shotStart);
    expect(heldTrace.Tick(shotStart + std::chrono::milliseconds(100), 2.0f, false), false,
           "no hold sample before the interval");
    expect(heldTrace.Tick(shotStart + std::chrono::milliseconds(260), 4.0f, true), true,
           "hold sample due after the interval");
    expect(heldTrace.Tick(shotStart + std::chrono::milliseconds(300), 3.0f, false), false,
           "hold sample interval restarts");
    expect(heldTrace.Released(shotStart + std::chrono::seconds(5), false), false,
           "paused game ticks do not end a hold");
    expect(heldTrace.Released(shotStart + std::chrono::milliseconds(5100), true), false,
           "a short gap after a pause does not end a hold");
    expect(heldTrace.Released(shotStart + std::chrono::milliseconds(5300), true), true,
           "missing ticks end a hold");
    const auto heldSummary = heldTrace.End();
    expect(heldTrace.Active(), false, "ending a hold clears the trace");
    expectInt(heldSummary.ticks, 2, "physics path ticks counted");
    expectInt(heldSummary.vmTicks, 1, "view-model path ticks counted");
    expect(heldSummary.maxError == 4.0f && heldSummary.meanError == 3.0f && heldSummary.lastError == 3.0f,
           true, "hold error statistics");
    expect(HeldObject::FormatDrop(HeldObject::DropReason::Released, heldSummary) ==
           "drop reason=released seconds=5.00 ticks=2 vmTicks=1 meanError=3.00 maxError=4.00 lastError=3.00",
           true, "drop line format");

    std::array<std::uint8_t, 0x2100> grabBytes{};
    const float heldDistance = 12.5f, heldPitch = 30.0f;
    const std::uint32_t heldHandle = (7u << 16) | 2u;
    std::memcpy(grabBytes.data() + HeldObject::kDistanceOffset, &heldDistance, sizeof(heldDistance));
    std::memcpy(grabBytes.data() + HeldObject::kAttachedAngles, &heldPitch, sizeof(heldPitch));
    std::memcpy(grabBytes.data() + HeldObject::kAttachedEntity, &heldHandle, sizeof(heldHandle));
    grabBytes[HeldObject::kIgnoreRelativePitch] = 1;
    const auto grabState = HeldObject::ReadGrabState(grabBytes.data());
    expect(grabState.distanceOffset == heldDistance && grabState.attachedAngles.x == heldPitch &&
           grabState.attachedHandle == heldHandle && grabState.ignoreRelativePitch &&
           !grabState.hasPreferredAngles, true, "grab state reads the controller fields");
    const auto pickupLine = HeldObject::FormatPickup("prop_weighted_cube", "models/cube.mdl", 12.0f,
                                                     grabState, 31.5f, false, true, true);
    expect(pickupLine.rfind("pickup class=prop_weighted_cube model=models/cube.mdl maxError=12.0 ignorePitch=1", 0) == 0 &&
           pickupLine.find("radius=31.5 column=0 aimAssist=1 anchor=1") != std::string::npos,
           true, "pickup line format");

    const auto nearAngle = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    const auto sameRotation = [](const HeldObject::Mat3 &a, const HeldObject::Mat3 &b) {
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                if (std::fabs(a.m[row][column] - b.m[row][column]) > 0.001f) return false;
        return true;
    };
    const HeldObject::Vec3 tiltedAngles{25.0f, -130.0f, 40.0f};
    const auto angleRoundTrip = HeldObject::MatrixToAngles(HeldObject::AnglesToMatrix(tiltedAngles));
    expect(nearAngle(angleRoundTrip.x, 25.0f) && nearAngle(angleRoundTrip.y, -130.0f) &&
           nearAngle(angleRoundTrip.z, 40.0f), true, "angles survive a matrix round trip");
    const auto straightUp = HeldObject::MatrixToAngles(HeldObject::AnglesToMatrix({-90.0f, 30.0f, 0.0f}));
    expect(nearAngle(straightUp.x, -90.0f) && nearAngle(straightUp.y, 30.0f), true,
           "a vertical matrix keeps its yaw");

    expect(HeldObject::SoftenTilt(0.0f) == 0.0f && std::fabs(HeldObject::SoftenTilt(4.0f)) < 1.0f &&
           std::fabs(HeldObject::SoftenTilt(-4.0f)) < 1.0f, true, "a nearly level gun stays nearly level");
    expect(HeldObject::SoftenTilt(60.0f) > 60.0f - HeldObject::kLevelSoftness &&
           HeldObject::SoftenTilt(-60.0f) == -HeldObject::SoftenTilt(60.0f), true, "a real tilt follows the wrist");
    expect(nearAngle(HeldObject::SoftenTilt(355.0f), HeldObject::SoftenTilt(-5.0f)) &&
           nearAngle(HeldObject::SoftenTilt(300.0f), HeldObject::SoftenTilt(-60.0f)), true, "tilt angles wrap");
    bool tiltNeverOutrunsWrist = true;
    for (float tilt = 0.0f; tilt < 120.0f; tilt += 0.25f) {
        const float step = HeldObject::SoftenTilt(tilt + 0.25f) - HeldObject::SoftenTilt(tilt);
        tiltNeverOutrunsWrist = tiltNeverOutrunsWrist && step >= 0.0f && step <= 0.2501f;
    }
    expect(tiltNeverOutrunsWrist, true, "softened tilt never outruns the wrist or turns back");

    const HeldObject::Vec3 carryPose{-37.0f, 90.0f, 0.0f};
    const auto levelPose = HeldObject::AnchoredAttachedAngles(carryPose, 0.0f, 0.0f);
    expect(nearAngle(levelPose.x, carryPose.x) && nearAngle(levelPose.y, carryPose.y) &&
           nearAngle(levelPose.z, carryPose.z), true, "a level gun gives the native carry pose");
    // UpdateObject applies the eye yaw alone on top of the attached angles.
    const HeldObject::Vec3 gunAngles{35.0f, 70.0f, -25.0f};
    const auto rigidPose = HeldObject::AnchoredAttachedAngles(carryPose, gunAngles.x, gunAngles.z);
    const HeldObject::Vec3 softGun{HeldObject::SoftenTilt(gunAngles.x), gunAngles.y, HeldObject::SoftenTilt(gunAngles.z)};
    const auto nativeResult = HeldObject::Multiply(HeldObject::AnglesToMatrix({0.0f, gunAngles.y, 0.0f}),
                                                   HeldObject::AnglesToMatrix(rigidPose));
    expect(sameRotation(nativeResult, HeldObject::Multiply(HeldObject::AnglesToMatrix(softGun),
                                                           HeldObject::AnglesToMatrix(carryPose))),
           true, "a tilted gun turns the object rigidly");

    const auto gunFrame = HeldObject::MakeRotationFrame(gunAngles);
    const auto gunRotation = HeldObject::AnglesToMatrix(gunAngles);
    bool frameMatches = true;
    for (int row = 0; row < 3; ++row) {
        frameMatches = frameMatches && gunFrame.m[row][3] == 0.0f;
        for (int column = 0; column < 3; ++column)
            frameMatches = frameMatches && gunFrame.m[row][column] == gunRotation.m[row][column];
    }
    expect(frameMatches, true, "carry frame holds the rotation alone");

    std::array<std::uint8_t, 0x2100> anchorBytes{};
    void *anchorController = anchorBytes.data();
    const std::uint32_t anchorHandle = (3u << 16) | 9u;
    const HeldObject::Vec3 pickupAngles{0.0f, 90.0f, 0.0f};
    HeldObject::Store(anchorController, HeldObject::kAttachedEntity, anchorHandle);
    HeldObject::Store(anchorController, HeldObject::kAttachedAngles, pickupAngles);
    HeldObject::Anchor anchor;
    anchor.Apply(anchorController, 40.0f, 0.0f);
    expect(anchor.Applied() && anchor.BaseAngles().y == 90.0f, true, "first anchored tick keeps the native angles");
    expectNear(HeldObject::Field<float>(anchorController, HeldObject::kDistanceOffset),
               -HeldObject::kNativeHoldDistance, "anchor removes the extra hold distance");
    expect(HeldObject::Field<std::uint8_t>(anchorController, HeldObject::kAllowOverhead) == 1, true,
           "anchor turns off the player box clamp");
    const auto tiltedAttached = HeldObject::Field<HeldObject::Vec3>(anchorController, HeldObject::kAttachedAngles);
    expect(sameRotation(HeldObject::AnglesToMatrix(tiltedAttached),
                        HeldObject::AnglesToMatrix(HeldObject::AnchoredAttachedAngles(pickupAngles, 40.0f, 0.0f))),
           true, "anchor writes the tilted attached angles");
    anchor.Apply(anchorController, -40.0f, 0.0f);
    expect(anchor.BaseAngles().y == 90.0f, true, "its own writes are not a new hold");
    expectNear(HeldObject::Field<float>(anchorController, HeldObject::kDistanceOffset),
               -HeldObject::kNativeHoldDistance, "distance offset does not accumulate");
    const auto nativePickup = [&](float yaw, float distanceOffset) {
        HeldObject::Store(anchorController, HeldObject::kAttachedAngles, HeldObject::Vec3{0.0f, yaw, 0.0f});
        HeldObject::Store(anchorController, HeldObject::kDistanceOffset, distanceOffset);
    };
    nativePickup(180.0f, 0.0f);
    anchor.Apply(anchorController, 0.0f, 0.0f);
    expect(anchor.BaseAngles().y == 180.0f, true, "native pickup angles start a new hold");
    expectNear(HeldObject::Field<float>(anchorController, HeldObject::kDistanceOffset),
               -HeldObject::kNativeHoldDistance, "a second hold starts from its own distance offset");
    anchor.Apply(anchorController, 30.0f, 0.0f);
    anchor.Release(anchorController);
    expect(!anchor.Applied() &&
           HeldObject::Field<HeldObject::Vec3>(anchorController, HeldObject::kAttachedAngles).y == 180.0f &&
           HeldObject::Field<std::uint8_t>(anchorController, HeldObject::kAllowOverhead) == 0 &&
           HeldObject::Field<float>(anchorController, HeldObject::kDistanceOffset) == 0.0f, true,
           "release restores what the hold started from");
    anchor.Apply(anchorController, 30.0f, 0.0f);
    nativePickup(45.0f, 5.0f);
    anchor.Release(anchorController);
    expect(HeldObject::Field<HeldObject::Vec3>(anchorController, HeldObject::kAttachedAngles).y == 45.0f &&
           HeldObject::Field<float>(anchorController, HeldObject::kDistanceOffset) == 5.0f &&
           HeldObject::Field<std::uint8_t>(anchorController, HeldObject::kAllowOverhead) == 0, true,
           "release after a new pickup leaves that hold alone");
    std::array<std::uint8_t, 0x2100> otherControllerBytes{};
    anchor.Apply(anchorController, 0.0f, 0.0f);
    anchor.Release(otherControllerBytes.data());
    expect(!anchor.Applied() && otherControllerBytes[HeldObject::kAllowOverhead] == 0, true,
           "another controller is never written");

    std::array<std::uint8_t, HeldObject::kEntitySlotBase + 3 * HeldObject::kEntitySlotSize> entitySlots{};
    int entityStub = 0;
    const void *entityPointer = &entityStub;
    const std::uint32_t entitySerial = 7;
    const auto entitySlot = HeldObject::kEntitySlotBase + 2 * HeldObject::kEntitySlotSize;
    std::memcpy(entitySlots.data() + entitySlot, &entityPointer, sizeof(entityPointer));
    std::memcpy(entitySlots.data() + entitySlot + 4, &entitySerial, sizeof(entitySerial));
    const auto entitySlotsAddress = reinterpret_cast<std::uintptr_t>(entitySlots.data());
    expect(HeldObject::EntityFromHandle(entitySlotsAddress, heldHandle) == &entityStub, true,
           "entity handle resolves through its slot");
    expect(HeldObject::EntityFromHandle(entitySlotsAddress, (8u << 16) | 2u) == nullptr, true,
           "stale entity serial resolves to nothing");
    expect(HeldObject::EntityFromHandle(entitySlotsAddress, 0xFFFFFFFFu) == nullptr, true,
           "invalid entity handle resolves to nothing");
    expect(HeldObject::EntityFromHandle(0, heldHandle) == nullptr, true,
           "missing entity list resolves to nothing");

    std::array<std::uint8_t, 0x40> conVarBytes{}, conVarParentBytes{};
    const char *conVarName = "sv_laser_cube_autoaim";
    auto *conVarParent = reinterpret_cast<char *>(conVarParentBytes.data());
    std::memcpy(conVarBytes.data() + HeldObject::kConVarName, &conVarName, sizeof(conVarName));
    std::memcpy(conVarBytes.data() + HeldObject::kConVarParent, &conVarParent, sizeof(conVarParent));
    const auto conVarAddress = reinterpret_cast<std::uintptr_t>(conVarBytes.data());
    expect(HeldObject::SetConVarInt(conVarAddress, "player_hold_object_in_column", 1), false,
           "a different cvar name is never written");
    expect(HeldObject::SetConVarInt(0, conVarName, 1), false, "missing cvar is not written");
    expect(HeldObject::SetConVarInt(conVarAddress, conVarName, 1), true, "cvar change is reported");
    expectInt(HeldObject::Field<int>(conVarParent, HeldObject::kConVarInt), 1, "cvar int written on the parent");
    expect(HeldObject::Field<float>(conVarParent, HeldObject::kConVarFloat) == 1.0f, true,
           "cvar float written on the parent");
    expect(HeldObject::SetConVarInt(conVarAddress, conVarName, 1), false, "unchanged cvar is left alone");

    float poseMatrix[3][4] = {{1,0,0,0}, {0,1,0,0}, {0,0,1,0}};
    float poseVelocity[3] = {0,0,0};
    float poseAngularVelocity[3] = {0,0,0};
    expect(IsUsableTrackedPose(poseMatrix, poseVelocity, poseAngularVelocity), true,
           "finite tracked pose is usable");
    poseMatrix[0][3] = std::numeric_limits<float>::quiet_NaN();
    expect(IsUsableTrackedPose(poseMatrix, poseVelocity, poseAngularVelocity), false,
           "nonfinite tracking position is rejected");
    poseMatrix[0][3] = 0;
    poseMatrix[1][2] = 1.01f;
    expect(IsUsableTrackedPose(poseMatrix, poseVelocity, poseAngularVelocity), false,
           "out-of-domain tracking rotation is rejected");
    poseMatrix[1][2] = 1.00001f;
    expect(IsUsableTrackedPose(poseMatrix, poseVelocity, poseAngularVelocity), true,
           "small matrix rounding error is accepted for clamped asin");
    poseMatrix[1][2] = 0;
    poseAngularVelocity[2] = std::numeric_limits<float>::infinity();
    expect(IsUsableTrackedPose(poseMatrix, poseVelocity, poseAngularVelocity), false,
           "nonfinite angular velocity is rejected");

    std::istringstream portalModeFull("PortalOrientationMode=FullRotation\n");
    const auto fullModeConfig = ParseConfig(portalModeFull, m2Defaults);
    expect(fullModeConfig.value.portalOrientationMode == PortalOrientation::Mode::FullRotation,
           true, "full portal rotation requires explicit config");
    std::istringstream portalModeHorizon("PortalOrientationMode=PreserveHorizon\n");
    const auto horizonModeConfig = ParseConfig(portalModeHorizon, fullModeConfig.value);
    expect(horizonModeConfig.value.portalOrientationMode == PortalOrientation::Mode::PreserveHorizon,
           true, "horizon-preserving mode parses");
    std::istringstream portalModeBad("PortalOrientationMode=Magic\n");
    const auto badPortalMode = ParseConfig(portalModeBad, horizonModeConfig.value);
    expect(badPortalMode.value.portalOrientationMode == PortalOrientation::Mode::PreserveHorizon,
           true, "invalid portal mode retains prior valid mode");
    expect(badPortalMode.errors.empty(), false, "invalid portal mode is diagnosed");
    std::istringstream roomscaleObserve("RoomscaleMode=Observe\n");
    const auto observedConfig = ParseConfig(roomscaleObserve, m2Defaults);
    expect(observedConfig.errors.empty(), true, "roomscale observe config is valid");
    expect(observedConfig.value.roomscaleMode == RoomscaleMotion::Mode::Observe, true,
           "roomscale observe config selects no-motion diagnostics");
    std::istringstream roomscaleActive("RoomscaleMode=ActiveExperimental\n");
    const auto activeConfig = ParseConfig(roomscaleActive, m2Defaults);
    expect(activeConfig.errors.empty(), true, "explicit experimental roomscale config is valid");
    expect(activeConfig.value.roomscaleMode == RoomscaleMotion::Mode::ActiveExperimental, true,
           "active roomscale requires explicit experimental mode name");
    std::istringstream roomscaleBad("RoomscaleMode=Active\n");
    const auto badRoomscaleConfig = ParseConfig(roomscaleBad, observedConfig.value);
    expect(badRoomscaleConfig.value.roomscaleMode == RoomscaleMotion::Mode::Observe, true,
           "invalid roomscale config retains previous mode");
    expect(badRoomscaleConfig.errors.size() == 1, true,
           "unsupported roomscale activation is diagnosed");
    RoomscaleMotion::Observer diagnostic;
    diagnostic.OnPose(true, {0.0f, 0.0f, 1.6f}, 1, 0.0f, 43.2f, true);
    diagnostic.OnPose(true, {0.1f, 0.0f, 1.6f}, 2, 0.0f, 43.2f, true);
    expect(diagnostic.OnCommand(1, true).has_value(), false, "off roomscale mode ignores poses and commands");
    expect(diagnostic.SetMode(RoomscaleMotion::Mode::Observe), true, "observe mode transition reported");
    diagnostic.OnPose(true, {5.0f, 0.0f, 1.6f}, 3, 0.0f, 43.2f, true);
    diagnostic.OnPose(true, {5.1f, 0.0f, 1.6f}, 4, 0.0f, 43.2f, true);
    diagnostic.OnPose(true, {9.0f, 0.0f, 1.6f}, 4, 0.0f, 43.2f, true);
    const auto observedStep = diagnostic.OnCommand(2, true);
    expect(observedStep.has_value(), true, "observe mode computes diagnostic intent");
    if (observedStep)
        expectVectorNear(*observedStep, {4.32f, 0.0f, 0.0f}, "observe mode reports unmoved intent");
    const auto observedSummary = diagnostic.TakeSummary();
    expect(observedSummary.steps == 1, true, "diagnostic summary counts consumed steps");
    expectNear(observedSummary.distanceUnits, 4.32f, "diagnostic summary measures intended distance");
    expect(diagnostic.TakeSummary().steps == 0, true, "diagnostic summary drains once");
    diagnostic.OnPose(true, {5.2f, 0.0f, 1.6f}, 5, 0.0f, 43.2f, true);
    expect(diagnostic.OnCommand(3, false).has_value(), false,
           "menu or missing gameplay gate discards pending intent");
    diagnostic.OnPose(true, {8.0f, 0.0f, 1.6f}, 6, 0.0f, 43.2f, true);
    expect(diagnostic.OnCommand(4, true).has_value(), false,
           "return from menu establishes a fresh baseline");
    diagnostic.OnPose(true, {8.1f, 0.0f, 1.6f}, 7, 0.0f, 43.2f, false);
    expect(diagnostic.OnCommand(5, true).has_value(), false,
           "poses observed in menus do not queue movement");
    diagnostic.OnPose(false, {}, 8, 0.0f, 43.2f, true);
    expect(diagnostic.OnCommand(6, true).has_value(), false,
           "invalid HMD pose blocks command consumption");
    expect(diagnostic.SetMode(RoomscaleMotion::Mode::Off), true, "disabling observation reported");
    diagnostic.OnPose(true, {5.2f, 0.0f, 1.6f}, 9, 0.0f, 43.2f, true);
    expect(diagnostic.OnCommand(7, true).has_value(), false, "disabled observer emits no movement intent");
    std::istringstream m2Options("TrackingMode=Standing\nMovementDirection=LeftController\n"
                                 "HeightOffsetMeters=0.25\nControllerPitchDegrees=15\n");
    const auto m2Valid = ParseConfig(m2Options, m2Defaults);
    expect(m2Valid.errors.empty(), true, "valid M2 config has no errors");
    expect(m2Valid.value.trackingMode == TrackingSpace::TrackingMode::Standing, true,
           "standing mode parsed");
    expect(m2Valid.value.movementDirection == TrackingSpace::MovementDirection::LeftController,
           true, "left controller movement parsed");
    expectNear(m2Valid.value.heightOffsetMeters, 0.25f, "height offset parsed");
    expectNear(m2Valid.value.controllerPitchDegrees, 15.0f, "controller pitch parsed");
    std::istringstream m2Right("MovementDirection=RightController\nHeightOffsetMeters=-0.5\n"
                               "ControllerPitchDegrees=-60\n");
    const auto m2Boundary = ParseConfig(m2Right, m2Defaults);
    expect(m2Boundary.errors.empty(), true, "M2 lower bounds valid");
    expect(m2Boundary.value.movementDirection == TrackingSpace::MovementDirection::RightController,
           true, "right controller movement parsed");
    std::istringstream m2Bad("TrackingMode=Floor\nMovementDirection=Neither\n"
                             "HeightOffsetMeters=nan\nControllerPitchDegrees=61\nSeatedMode=true\n");
    const auto m2Rejected = ParseConfig(m2Bad, m2Valid.value);
    expect(m2Rejected.value.trackingMode == m2Valid.value.trackingMode, true,
           "invalid tracking mode retains previous");
    expect(m2Rejected.value.movementDirection == m2Valid.value.movementDirection, true,
           "invalid movement direction retains previous");
    expectNear(m2Rejected.value.heightOffsetMeters, 0.25f,
               "invalid height offset retains previous");
    expectNear(m2Rejected.value.controllerPitchDegrees, 15.0f,
               "invalid controller pitch retains previous");
    expect(m2Rejected.errors.size() == 5, true, "invalid M2 entries and legacy key reported");

    std::istringstream badReticleOptions("ExperimentalStereoReticle=maybe\nReticleDistanceScaling=0\n");
    expectInt(static_cast<int>(ParseConfig(badReticleOptions, ConfigSnapshot{}).errors.size()), 2,
              "invalid reticle renderer/scaling options must not silently change the working native path");
    std::istringstream fixedAtlasReticle("ExperimentalStereoReticle=true\nReticleDistanceScaling=false\n");
    const auto oldReticle = ParseConfig(fixedAtlasReticle, ConfigSnapshot{});
    expect(oldReticle.value.experimentalStereoReticle, true, "atlas rollback can be explicitly selected");
    expect(oldReticle.value.reticleDistanceScaling, false, "distance scaling can be explicitly disabled");
    std::istringstream malformedReticleReload("ExperimentalStereoReticle=1\nReticleDistanceScaling=1\n");
    const auto keptReticle = ParseConfig(malformedReticleReload, oldReticle.value);
    expect(keptReticle.value.experimentalStereoReticle, true, "malformed renderer reload retains previous choice");
    expect(keptReticle.value.reticleDistanceScaling, false, "malformed scaling reload retains fixed-size choice");

    std::istringstream badVerbose("VerboseDiagnostics=maybe\n");
    expectInt(static_cast<int>(ParseConfig(badVerbose, ConfigSnapshot{}).errors.size()), 1,
              "malformed verbose diagnostics cannot silently enable continuous logging");
    expect(ConfigSnapshot{}.verboseDiagnostics, false, "periodic diagnostic spam is off by default");
    std::istringstream enableVerbose("VerboseDiagnostics=true\n");
    const auto verbose = ParseConfig(enableVerbose, ConfigSnapshot{});
    expect(verbose.value.verboseDiagnostics, true, "detailed summaries remain available on explicit request");
    std::istringstream invalidVerbose("VerboseDiagnostics=1\n");
    expect(ParseConfig(invalidVerbose, verbose.value).value.verboseDiagnostics, true,
           "malformed diagnostics reload retains the last valid choice");

    const auto menuCrop = HudCapture::MenuTextureMapping(2528, 2704, 1280, 720, true);
    expect(menuCrop.has_value(), true, "menu mapping accepts a valid cropped window");
    if (menuCrop) {
        expectNear(menuCrop->bounds.uMax, 0.506329f, "menu uses submitted texture width");
        expectNear(menuCrop->bounds.vMax, 0.266272f, "menu uses submitted texture height");
        expectNear(menuCrop->texelAspect, 0.525888f, "menu texel aspect preserves crop proportions");
    }
    for (const auto &size : {std::array<int, 4>{0, 720, 1280, 720},
                            std::array<int, 4>{1280, 0, 1280, 720},
                            std::array<int, 4>{1280, 720, 0, 720},
                            std::array<int, 4>{1280, 720, 1280, 0},
                            std::array<int, 4>{1280, 720, -1, 720},
                            std::array<int, 4>{-1, 720, 1280, 720}}) {
        expect(HudCapture::MenuTextureMapping(size[0], size[1], size[2], size[3], true).has_value(),
               false, "unavailable dimensions never produce OpenVR menu geometry");
        expect(HudCapture::MenuTextureMapping(size[0], size[1], size[2], size[3], false).has_value(),
               false, "main menu also hides for unavailable window or texture dimensions");
    }
    const auto oversizedMenu = HudCapture::MenuTextureMapping(1280, 720, 2560, 360, true);
    if (oversizedMenu) {
        expectNear(oversizedMenu->bounds.uMax, 1.0f, "oversized menu width clamps to texture");
        expectNear(oversizedMenu->bounds.vMax, 0.5f, "menu height retains valid partial crop");
        expectNear(oversizedMenu->texelAspect, 0.5f, "menu aspect follows clamped bounds");
    } else expect(false, true, "oversized valid menu stays available");
    const auto fullMenu = HudCapture::MenuTextureMapping(2528, 2704, 1280, 720, false);
    if (fullMenu) {
        expectNear(fullMenu->bounds.uMax, 1.0f, "main menu uses entire submitted backbuffer");
        expectNear(fullMenu->texelAspect, 1.0f, "main menu retains square texel aspect");
    } else expect(false, true, "valid main menu remains available");
    const auto extremeMenu = HudCapture::MenuTextureMapping(
        (std::numeric_limits<int>::max)(), 1, 1, (std::numeric_limits<int>::max)(), true);
    expect(extremeMenu && std::isfinite(extremeMenu->texelAspect) && extremeMenu->texelAspect > 0,
           true, "extreme positive menu dimensions produce finite positive aspect");

    RenderTargetRetryState targetRetry;
    expect(targetRetry.CanAttempt(0, false), false, "unavailable device does not allocate or consume retry budget");
    expect(targetRetry.CanAttempt(0, true), true, "initial target allocation can proceed");
    targetRetry.RecordFailure(0);
    expect(targetRetry.CanAttempt(999, true), false, "failed targets do not retry every frame");
    expect(targetRetry.CanAttempt(1000, true), true, "transient target failure gets a delayed retry");
    targetRetry.RecordFailure(1000);
    targetRetry.RecordFailure(2000);
    expect(targetRetry.CanAttempt(100000, true), false, "persistent target failure exhausts bounded retry budget");
    targetRetry.ResetForDevice();
    expect(targetRetry.CanAttempt(100000, false), false, "new unavailable device still cannot allocate");
    expect(targetRetry.CanAttempt(100000, true), true, "new device lifecycle rearms target recovery");
    targetRetry.RecordFailure(100000);
    targetRetry.RecordSuccess();
    expect(targetRetry.CanAttempt(100001, true), true, "successful allocation resets transient failure budget");

    SharedRuntimeSession<int> sharedSession;
    int sessionObject = 7, sessionInitializations = 0, sessionShutdowns = 0;
    const auto startSession = [&]() { ++sessionInitializations; return &sessionObject; };
    const auto stopSession = [&]() { ++sessionShutdowns; };
    expect(sharedSession.Acquire(startSession) == &sessionObject, true, "first runtime lease initializes session");
    expect(sharedSession.Acquire(startSession) == &sessionObject, true, "second lease shares same runtime session");
    expectInt(sessionInitializations, 1, "D3D bootstrap and VR runtime never initialize OpenVR twice");
    sharedSession.Release(stopSession);
    expectInt(sessionShutdowns, 0, "bootstrap release does not shut down adopted session");
    sharedSession.Release(stopSession);
    expectInt(sessionShutdowns, 1, "last runtime owner shuts OpenVR down exactly once");
    sharedSession.Release(stopSession);
    expectInt(sessionShutdowns, 1, "extra release cannot duplicate runtime shutdown");
    expect(sharedSession.Acquire([]() -> int * { return nullptr; }) == nullptr, true,
           "failed OpenVR bootstrap publishes no session");
    sharedSession.Release(stopSession);
    expectInt(sessionShutdowns, 1, "failed initialization has no shutdown ownership");
    expect(sharedSession.Acquire(startSession) == &sessionObject, true, "runtime can recover after failed bootstrap");
    expectInt(sessionInitializations, 2, "fresh lifecycle initializes once after previous shutdown");
    sharedSession.Release(stopSession);

    const float crouchFrame = 0.016f;
    PhysicalCrouch::State crouch;
    expect(crouch.UpdateIntent(true, 0.24f, 0.25f, crouchFrame), false, "head above crouch threshold stays standing");
    expect(crouch.UpdateIntent(true, 0.25f, 0.25f, crouchFrame), true, "head at crouch threshold ducks");
    expect(crouch.UpdateIntent(true, 0.21f, 0.25f, crouchFrame), true, "crouch hysteresis keeps ducking just above threshold");
    expect(crouch.UpdateIntent(true, 0.19f, 0.25f, crouchFrame), true, "quick dip holds duck so Source can finish it");
    expect(crouch.UpdateIntent(true, 0.19f, 0.25f, 0.6f), false, "head more than 5 cm above threshold stands up");
    expect(crouch.UpdateIntent(true, 0.50f, 0.25f, crouchFrame), true, "deep crouch ducks again");
    expect(crouch.UpdateIntent(false, 0.50f, 0.25f, crouchFrame), false, "menu or cursor releases physical crouch");
    expect(crouch.UpdateIntent(true, std::numeric_limits<float>::quiet_NaN(), 0.25f, crouchFrame), false,
           "invalid head height never ducks");

    PhysicalCrouch::State head;
    expectNear(head.UpdateHeadDrop(1.2f, crouchFrame), 0.0f, "first head sample is the standing height");
    expectNear(head.UpdateHeadDrop(1.6f, 1.0f), -0.3f, "standing height rises slowly toward a taller head");
    expectNear(head.UpdateHeadDrop(1.6f, 10.0f), 0.0f, "standing up after a low recenter reaches the real height");
    expectNear(head.UpdateHeadDrop(1.3f, crouchFrame), 0.3f, "crouch is measured from the real standing height");
    head.Recalibrate();
    expectNear(head.UpdateHeadDrop(1.0f, crouchFrame), 0.0f, "recenter restarts the standing height");
    head.UpdateHeadDrop(1.5f, 0.5f);
    expectNear(head.UpdateHeadDrop(1.0f, crouchFrame), 0.05f, "headset lifted briefly barely moves the standing height");

    const float crouchThresholdUnits = 10.0f;
    PhysicalCrouch::State camera;
    expectNear(camera.UpdateCompensation(64.0f, -4.0f, crouchThresholdUnits, true, crouchFrame), 0.0f,
               "standing view follows the head 1:1");
    camera.UpdateIntent(true, 0.4f, 0.25f, crouchFrame);
    expectNear(camera.UpdateCompensation(46.0f, -12.0f, crouchThresholdUnits, true, 0.05f), 5.0f,
               "compensation follows Source's duck transition");
    expectNear(camera.UpdateCompensation(28.0f, -10.0f, crouchThresholdUnits, true, 0.05f), 10.0f,
               "head at threshold puts the camera exactly on Source's ducked eye");
    expectNear(camera.UpdateCompensation(28.0f, -20.0f, crouchThresholdUnits, true, 0.05f), 10.0f,
               "below the threshold the camera follows the head 1:1");
    expectNear(camera.UpdateCompensation(28.0f, -36.0f, crouchThresholdUnits, true, 0.1f), 22.0f,
               "deep squat stops the camera above the floor");
    expectNear(camera.UpdateCompensation(28.0f, -36.0f, crouchThresholdUnits, false, 0.1f), 22.0f,
               "airborne frames hold the compensation");

    PhysicalCrouch::State rise;
    rise.UpdateIntent(true, 0.4f, 0.25f, crouchFrame);
    rise.UpdateCompensation(28.0f, -10.0f, crouchThresholdUnits, true, 0.05f);
    rise.UpdateIntent(true, 0.1f, 0.25f, 1.0f);
    expect(rise.CameraSettling(), true, "camera is settling once the physical crouch is released");
    expectNear(rise.UpdateCompensation(64.0f, -8.0f, crouchThresholdUnits, true, 0.225f), -14.0f,
               "camera rises at half its travel after half the ease, whatever Source's unduck did");
    expectNear(rise.UpdateCompensation(64.0f, -8.0f, crouchThresholdUnits, true, 0.1125f), -4.375f,
               "camera rise follows the ease curve");
    expectNear(rise.UpdateCompensation(64.0f, -8.0f, crouchThresholdUnits, true, 0.1125f), 0.0f,
               "a head that stopped midway still gets the camera back within the slowest rise");
    expect(rise.CameraSettling(), false, "finished rise stops settling");
    expectNear(rise.UpdateCompensation(28.0f, -4.0f, crouchThresholdUnits, true, 0.1f), 0.0f,
               "crouch-button duck while physically standing is not compensated");

    PhysicalCrouch::State fastRise;
    fastRise.UpdateIntent(true, 0.4f, 0.25f, crouchFrame);
    fastRise.UpdateCompensation(28.0f, -10.0f, crouchThresholdUnits, true, 0.05f);
    fastRise.UpdateIntent(true, 0.1f, 0.25f, 1.0f);
    expectNear(fastRise.UpdateCompensation(64.0f, 0.0f, crouchThresholdUnits, true, 0.1f), -23.328f,
               "a head that stands up fast pulls the camera up at the fastest rise");
    expectNear(fastRise.UpdateCompensation(64.0f, 0.0f, crouchThresholdUnits, true, 0.15f), 0.0f,
               "a fast rise ends with the fastest rise time");

    PhysicalCrouch::State again;
    again.UpdateIntent(true, 0.4f, 0.25f, crouchFrame);
    again.UpdateCompensation(28.0f, -10.0f, crouchThresholdUnits, true, 0.05f);
    again.UpdateIntent(true, 0.1f, 0.25f, 1.0f);
    again.UpdateCompensation(64.0f, -8.0f, crouchThresholdUnits, true, 0.225f);
    again.UpdateIntent(true, 0.4f, 0.25f, crouchFrame);
    expectNear(again.UpdateCompensation(60.0f, -12.0f, crouchThresholdUnits, true, crouchFrame), -9.0f,
               "crouching again mid-rise holds the camera until Source catches up");

    PhysicalCrouch::State tall;
    tall.UpdateIntent(true, 0.4f, 0.25f, crouchFrame);
    expectNear(tall.UpdateCompensation(28.0f, 6.0f, crouchThresholdUnits, true, 0.05f), -6.0f,
               "head above its calibrated height still fits the ducked hull");

    PhysicalCrouch::State blocked;
    blocked.UpdateIntent(true, 0.4f, 0.25f, crouchFrame);
    blocked.UpdateCompensation(28.0f, -17.0f, crouchThresholdUnits, true, 0.5f);
    blocked.UpdateIntent(true, 0.0f, 0.25f, 1.0f);
    expectNear(blocked.UpdateCompensation(28.0f, -5.0f, crouchThresholdUnits, true, 0.1f), 5.0f,
               "blocked stand keeps the camera on Source's ducked eye as the head rises");
    expectNear(blocked.UpdateCompensation(28.0f, 0.0f, crouchThresholdUnits, true, 0.1f), 0.0f,
               "blocked stand needs no compensation with the head fully up");
    expectNear(blocked.UpdateCompensation(-1.0f, 0.0f, crouchThresholdUnits, true, crouchFrame), 0.0f,
               "invalid view offset resets compensation");

    PhysicalCrouch::State airborne;
    airborne.UpdateIntent(true, 0.4f, 0.25f, crouchFrame);
    expectNear(airborne.UpdateCompensation(28.0f, -17.0f, crouchThresholdUnits, false, 0.1f), 0.0f,
               "airborne duck raises the origin, so the eye is not compensated");
    expectNear(airborne.UpdateCompensation(28.0f, -17.0f, crouchThresholdUnits, true, 0.025f), 5.0f,
               "landing ducked eases compensation in at the speed limit");

    if (failures) return 1;
    std::cout << "stabilization tests passed\n";
    return 0;
}

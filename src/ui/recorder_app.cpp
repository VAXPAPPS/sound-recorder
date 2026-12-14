/// @file recorder_app.cpp
/// @brief VAXP Sound Recorder — Studio Waveform Tape, Dual-Channel VU Metering,
///        Morphing Record Button, Chapter Markers, Variable-Speed Playback, and Spring Sidebar.

#include "ui/recorder_app.hpp"
#include "ui/recorder_canvas.hpp"
#include "core/global_menu_exporter.hpp"
#include "core/i18n.hpp"
#include "core/sound_engine.hpp"

#include "enki/animation/ticker.hpp"
#include "enki/app/app.hpp"
#include "enki/app/theme.hpp"
#include "enki/platform/platform.hpp"
#include "enki/rendering/canvas.hpp"
#include "enki/rendering/color.hpp"
#include "enki/rendering/paint.hpp"
#include "enki/widgets/container.hpp"
#include "enki/widgets/flexbox.hpp"
#include "enki/widgets/gesture_detector.hpp"
#include "enki/widgets/scroll_view.hpp"
#include "enki/widgets/stack.hpp"
#include "enki/widgets/text.hpp"
#include "enki/widgets/tooltip.hpp"
#include "enki/widgets/window_frame.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace vrec {

using namespace enki;

namespace {

WidgetPtr makeDirText(std::string str, TextStyle style, TextDirection dir) {
    auto t = text(std::move(str), std::move(style));
    t->text_direction = dir;
    return t;
}

std::vector<WidgetPtr> maybeMirror(std::vector<WidgetPtr> items, bool rtl) {
    if (rtl) std::reverse(items.begin(), items.end());
    return items;
}

WidgetPtr makeEllipsisText(std::string str, TextStyle style, TextAlign align = TextAlign::Start,
                           TextDirection dir = TextDirection::LTR) {
    auto t = std::make_shared<Text>(std::move(str), std::move(style));
    t->max_lines      = 1;
    t->overflow       = TextOverflow::Ellipsis;
    t->soft_wrap      = false;
    t->text_align     = align;
    t->text_direction = dir;
    return t;
}

TooltipOptions transparentTooltipStyle(const ThemeData& theme) {
    TooltipOptions opts;
    opts.background_color = Colors::Transparent;
    opts.border_color     = Colors::Transparent;
    opts.border_width     = 0.0f;
    opts.elevation        = 0.0f;
    opts.shadow_color     = Colors::Transparent;
    opts.arrow_size       = 0.0f;
    opts.text_color       = theme.text;
    opts.font_size        = 11.5f;
    return opts;
}

// ── 4-Axis GPU Spring Reveal RenderBox for Floating Island Recordings Sidebar ──

class RenderSidebarSpring : public RenderBox {
public:
    float progress_   = 1.0f;
    float full_width_ = 276.0f;

    RenderSidebarSpring(float p, float fw) : progress_(p), full_width_(fw) {
        applyWidth();
    }

    void update(float p, float fw) {
        if (std::abs(progress_ - p) > 1e-4f || std::abs(full_width_ - fw) > 0.1f) {
            progress_   = p;
            full_width_ = fw;
            applyWidth();
            markNeedsLayout();
            markNeedsPaint();
        }
    }

    bool hitTest(HitTestResult& result, Point localPoint) override {
        if (progress_ < 0.05f) return false;
        return RenderBox::hitTest(result, localPoint);
    }

    bool hitTestChildren(HitTestResult& result, Point localPoint) override {
        if (progress_ < 0.05f) return false;
        return RenderBox::hitTestChildren(result, localPoint);
    }

    void paint(PaintContext& ctx) override {
        if (progress_ <= 0.002f || size_.width <= 0.5f || size_.height <= 0.5f) return;

        const float p     = std::clamp(progress_, 0.0f, 1.08f);
        const float alpha = std::clamp(p * 1.15f, 0.0f, 1.0f);
        const float dx    = (p - 1.0f) * 32.0f;
        const float sc    = 0.93f + 0.07f * p;

        const Rect clip_rect{ctx.offset.x, ctx.offset.y, size_.width + 4.0f, size_.height};
        const float px = ctx.offset.x + full_width_ * 0.5f;
        const float py = ctx.offset.y + size_.height * 0.5f;

        auto& c = ctx.canvas;
        c.save();
        c.clipRect(clip_rect, true);
        if (alpha < 0.995f) c.saveLayerAlpha(alpha, &clip_rect);
        if (std::abs(dx) > 0.05f || std::abs(sc - 1.0f) > 0.001f) {
            c.translate(px + dx, py);
            c.scale(sc, sc);
            c.translate(-px, -py);
        }
        for (auto* child : children_) {
            if (child) {
                auto child_ctx = ctx.withOffset(child->offset());
                child->paint(child_ctx);
            }
        }
        if (alpha < 0.995f) c.restore();
        c.restore();
    }

private:
    void applyWidth() {
        FlexboxStyle st;
        st.width  = StyleValue::point(std::max(0.0f, full_width_ * std::clamp(progress_, 0.0f, 1.0f)));
        st.height = StyleValue::percent(100.0f);
        applyFlexboxStyle(anuNode(), st);
    }
};

class SidebarSpringWidget : public SingleChildRenderObjectWidget {
public:
    float progress;
    float full_width;

    SidebarSpringWidget(float p, float fw, WidgetPtr child)
        : SingleChildRenderObjectWidget(Key::string("vrec_sidebar_spring"), std::move(child)),
          progress(p), full_width(fw) {}

    [[nodiscard]] std::string_view typeName() const override { return "SidebarSpringWidget"; }
    [[nodiscard]] std::unique_ptr<RenderObject> createRenderObject(BuildContext&) override {
        return std::make_unique<RenderSidebarSpring>(progress, full_width);
    }
    void updateRenderObject(BuildContext&, RenderObject& ro) override {
        static_cast<RenderSidebarSpring&>(ro).update(progress, full_width);
    }
};

// ── Main Studio Sound Recorder Application State ──

class RecorderAppState : public State {
public:
    void initState() override {
        State::initState();
        last_tick_ = std::chrono::steady_clock::now();

        refreshLibrary();
        menu_exporter_.start(currentMenuState());

        locale_slot_ = I18n::onLocaleChanged().connect([this](const Locale&) {
            if (mounted()) {
                menu_exporter_.sync_state(currentMenuState());
                setState([] {});
            }
        });

        if (auto* plat = Platform::instance()) {
            text_slot_ = plat->onTextInput().connect([this](std::string_view utf8) {
                if (!mounted() || !renaming_ || utf8.empty()) return;
                if (static_cast<unsigned char>(utf8[0]) < 0x20) return;
                setState([this, s = std::string(utf8)]() {
                    if (rename_buf_.size() < 64) rename_buf_ += s;
                });
            });

            key_slot_ = plat->onKeyDown().connect([this](int key, int mods) {
                if (!mounted()) return;
                const bool ctrl = (mods & 2) != 0 || (mods & 4) != 0;

                if (renaming_) {
                    if (key == 0xff1b || key == 256) {
                        setState([this]() { renaming_ = false; rename_buf_.clear(); });
                    } else if (key == 0xff0d || key == 0xff8d || key == 257 || key == 335) {
                        commitRename();
                    } else if (key == 0xff08 || key == 0x08 || key == 259) {
                        if (!rename_buf_.empty()) {
                            setState([this]() {
                                while (!rename_buf_.empty() &&
                                       (static_cast<unsigned char>(rename_buf_.back()) & 0xC0) == 0x80) {
                                    rename_buf_.pop_back();
                                }
                                if (!rename_buf_.empty()) rename_buf_.pop_back();
                            });
                        }
                    }
                    return;
                }

                if (ctrl) {
                    char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(key & 0xFF)));
                    if (ch == 'r') { toggleRecord(); return; }
                    if (ch == 'o') { SoundEngine::openRecordingsFolder(); return; }
                    if (ch == 'b') { toggleSidebar(); return; }
                    if (ch == 'q') {
                        if (App::instance()) App::instance()->quit();
                        return;
                    }
                }

                if (key == 0xff1b || key == 256) {
                    setState([this]() { confirm_delete_ = false; });
                } else if (key == 'm' || key == 'M') {
                    if (engine_.isRecording()) {
                        engine_.addMarker();
                        showToast(i18n::tr("Chapter marker added at {time}", {
                            {"time", SoundEngine::formatDuration(engine_.recordingElapsed(), true)},
                        }), false);
                    }
                } else if (key == ' ') {
                    if (engine_.isRecording()) {
                        engine_.togglePauseRecording();
                        setState([] {});
                    } else {
                        togglePlayback();
                    }
                } else if (key == 0xff51 || key == 263) { // Left
                    if (engine_.isPlaybackLoaded()) engine_.skipSeconds(-5.0);
                } else if (key == 0xff53 || key == 262) { // Right
                    if (engine_.isPlaybackLoaded()) engine_.skipSeconds(5.0);
                }
            });
        }

        // 60fps Studio Animation & Audio Telemetry Heartbeat (Zero Idle Rebuilds!)
        frame_cb_ = SchedulerBinding::instance().addFrameCallback([this]() {
            if (!mounted()) return;

            auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - last_tick_).count();
            last_tick_ = now;
            dt = std::clamp(dt, 0.001f, 0.05f);

            bool needs_rebuild = false;
            const bool rec  = engine_.isRecording();
            const bool play = engine_.isPlaying();

            // 1. Sidebar 4-axis spring
            const float sb_target = show_sidebar_ ? 1.0f : 0.0f;
            if (std::abs(sb_target - sidebar_pos_) > 0.0008f || std::abs(sidebar_vel_) > 0.002f) {
                const float sb_force = (sb_target - sidebar_pos_) * 340.0f - sidebar_vel_ * 26.5f;
                sidebar_vel_ += sb_force * dt;
                sidebar_pos_ += sidebar_vel_ * dt;
                if (std::abs(sb_target - sidebar_pos_) < 0.0008f && std::abs(sidebar_vel_) < 0.002f) {
                    sidebar_pos_ = sb_target;
                    sidebar_vel_ = 0.0f;
                }
                needs_rebuild = true;
            }

            // 2. Record button morph spring (0 = circle, 1 = stop square)
            const float morph_target = rec ? 1.0f : 0.0f;
            if (std::abs(morph_target - rec_morph_) > 0.001f) {
                rec_morph_ += (morph_target - rec_morph_) * (1.0f - std::exp(-16.0f * dt));
                if (std::abs(morph_target - rec_morph_) < 0.002f) rec_morph_ = morph_target;
                needs_rebuild = true;
            }

            // 3. Live VU Meter + Peak-Hold Ballistics
            MeterSnapshot ms = engine_.meterSnapshot();
            if (rec || play) {
                const float atk = 1.0f - std::exp(-24.0f * dt);
                smooth_db_l_ += (ms.db_l - smooth_db_l_) * atk;
                smooth_db_r_ += (ms.db_r - smooth_db_r_) * atk;
                if (smooth_db_l_ > peak_db_l_) peak_db_l_ = smooth_db_l_;
                if (smooth_db_r_ > peak_db_r_) peak_db_r_ = smooth_db_r_;
                peak_db_l_ = std::max(smooth_db_l_, peak_db_l_ - 18.0f * dt);
                peak_db_r_ = std::max(smooth_db_r_, peak_db_r_ - 18.0f * dt);
                float target_e = std::clamp((std::max(ms.rms_l, ms.rms_r)) * 2.2f, 0.0f, 1.0f);
                smooth_energy_ += (target_e - smooth_energy_) * atk;
                clipping_      = ms.clipping;
                needs_rebuild  = true;
            } else if (smooth_db_l_ > -59.5f || peak_db_l_ > -59.5f || smooth_energy_ > 0.005f) {
                smooth_db_l_   = std::max(-60.0f, smooth_db_l_ - 90.0f * dt);
                smooth_db_r_   = std::max(-60.0f, smooth_db_r_ - 90.0f * dt);
                peak_db_l_     = std::max(-60.0f, peak_db_l_ - 40.0f * dt);
                peak_db_r_     = std::max(-60.0f, peak_db_r_ - 40.0f * dt);
                smooth_energy_ = std::max(0.0f, smooth_energy_ - 3.5f * dt);
                clipping_      = false;
                needs_rebuild  = true;
            }

            // 4. Toast timer
            if (toast_timer_ > 0.0f) {
                toast_timer_ = std::max(0.0f, toast_timer_ - dt);
                if (toast_timer_ <= 0.0f) {
                    toast_msg_.clear();
                    needs_rebuild = true;
                }
            }

            // 5. Window resize tracking
            if (App::instance()) {
                Size wsz = App::instance()->window().getSize();
                if (wsz.width > 200.0f && std::abs(wsz.width - last_win_w_) > 1.0f) {
                    last_win_w_   = wsz.width;
                    needs_rebuild = true;
                }
            }

            // 6. Rename cursor blink
            if (renaming_) {
                blink_accum_ += dt;
                if (blink_accum_ >= 0.5f) {
                    blink_accum_  = 0.0f;
                    needs_rebuild = true;
                }
            }

            processMenuActions();

            if (needs_rebuild) {
                setState([this, dt]() {
                    anim_time_ += static_cast<double>(dt);
                });
            } else {
                anim_time_ += static_cast<double>(dt);
            }
        });
    }

    void dispose() override {
        if (locale_slot_ != 0) {
            I18n::onLocaleChanged().disconnect(locale_slot_);
            locale_slot_ = 0;
        }
        if (frame_cb_ != 0) {
            SchedulerBinding::instance().removeFrameCallback(frame_cb_);
            frame_cb_ = 0;
        }
        if (auto* plat = Platform::instance()) {
            if (key_slot_ != 0)  plat->onKeyDown().disconnect(key_slot_);
            if (text_slot_ != 0) plat->onTextInput().disconnect(text_slot_);
        }
        (void)engine_.stopRecording();
        engine_.stopPlayback();
        menu_exporter_.stop();
        State::dispose();
    }

    WidgetPtr build(BuildContext&) override {
        return themeBuilder([this](BuildContext&, const ThemeData& theme) -> WidgetPtr {
            menu_exporter_.sync_state(currentMenuState());

            const bool dark   = theme.is_dark;
            const bool rtl    = i18n::is_rtl();
            const TextDirection dir = i18n::text_direction();
            const bool rec    = engine_.isRecording();
            const bool paused = engine_.isRecordingPaused();
            const bool play   = engine_.isPlaying();

            // ── Transparent Sovereign CSD Header (Mathematically Centered) ──
            WidgetPtr leading = container({
                .max_width = 185_px,
                .child = row({
                    .align_items = Align::Center,
                    .gap = 10.0f,
                    .children = maybeMirror({
                        // Sidebar toggle — intentionally NO tooltip
                        gestureDetector({
                            .child = container({
                                .color = show_sidebar_
                                             ? theme_colors::withAlpha(theme.accent, dark ? 0.22f : 0.14f)
                                             : (dark ? 0x16FFFFFF : 0x0E000000),
                                .border_radius = BorderRadius::circular(8.0f),
                                .align = Alignment::Center,
                                .width = 30_px,
                                .height = 28_px,
                                .child = gfx::sidebarGlyph(show_sidebar_ ? theme.accent : theme.text, 15.0f),
                            }),
                            .on_tap = [this]() { toggleSidebar(); },
                        }),
                        makeEllipsisText(i18n::tr("Sound Recorder"), {
                            .color = theme.text,
                            .font_size = 13.5f,
                            .font_weight = FontWeight::Bold,
                        }, TextAlign::Start, dir),
                    }, rtl),
                }),
            });

            char gain_buf[16];
            std::snprintf(gain_buf, sizeof(gain_buf), "%.1f×", engine_.inputGain());

            WidgetPtr preset_pill = gestureDetector({
                .child = tooltip(
                    container({
                        .color = dark ? 0x1AFFFFFF : 0x10000000,
                        .border_radius = BorderRadius::circular(14.0f),
                        .border = Border(dark ? 0x1FFFFFFF : 0x16000000, 1.0f),
                        .align = Alignment::Center,
                        .height = 28_px,
                        .padding = StyleInsets::symmetric(0.0f, 10.0f),
                        .child = makeDirText(SoundEngine::presetLabel(preset_), {
                            .color = theme.text,
                            .font_size = 11.5f,
                            .font_weight = FontWeight::Medium,
                        }, dir),
                    }),
                    i18n::tr("Cycle Recording Quality"),
                    transparentTooltipStyle(theme)),
                .on_tap = [this]() {
                    if (engine_.isRecording()) return;
                    int next = (static_cast<int>(preset_) + 1) % 3;
                    setState([this, next]() { preset_ = static_cast<QualityPreset>(next); });
                    menu_exporter_.sync_state(currentMenuState());
                },
            });

            const bool gate_on = engine_.noiseGate();
            WidgetPtr gate_pill = gestureDetector({
                .child = tooltip(
                    container({
                        .color = gate_on ? theme_colors::withAlpha(theme.accent, dark ? 0.24f : 0.14f)
                                         : (dark ? 0x1AFFFFFF : 0x10000000),
                        .border_radius = BorderRadius::circular(14.0f),
                        .border = Border(gate_on ? theme_colors::withAlpha(theme.accent, 0.45f)
                                                 : (dark ? 0x1FFFFFFF : 0x16000000), 1.0f),
                        .align = Alignment::Center,
                        .height = 28_px,
                        .padding = StyleInsets::symmetric(0.0f, 10.0f),
                        .child = makeDirText(gate_on ? i18n::tr("Gate On") : i18n::tr("Gate Off"), {
                            .color = gate_on ? theme.accent : theme.disabled_text,
                            .font_size = 11.5f,
                            .font_weight = FontWeight::Bold,
                        }, dir),
                    }),
                    i18n::tr("Toggle Speech Noise Gate"),
                    transparentTooltipStyle(theme)),
                .on_tap = [this]() {
                    engine_.setNoiseGate(!engine_.noiseGate());
                    setState([] {});
                    menu_exporter_.sync_state(currentMenuState());
                },
            });

            WidgetPtr gain_cluster = container({
                .color = dark ? 0x1AFFFFFF : 0x10000000,
                .border_radius = BorderRadius::circular(14.0f),
                .border = Border(dark ? 0x1FFFFFFF : 0x16000000, 1.0f),
                .align = Alignment::Center,
                .height = 28_px,
                .padding = StyleInsets::symmetric(0.0f, 8.0f),
                .child = row({
                    .align_items = Align::Center,
                    .gap = 6.0f,
                    .children = {
                        gestureDetector({
                            .child = text("−", {.color = theme.text, .font_size = 13.0f, .font_weight = FontWeight::Bold}),
                            .on_tap = [this]() { engine_.setInputGain(engine_.inputGain() - 0.2f); setState([] {}); },
                        }),
                        makeDirText(i18n::tr("Gain {value}", {{"value", gain_buf}}), {.color = theme.text, .font_size = 11.0f, .font_weight = FontWeight::Bold}, dir),
                        gestureDetector({
                            .child = text("+", {.color = theme.text, .font_size = 13.0f, .font_weight = FontWeight::Bold}),
                            .on_tap = [this]() { engine_.setInputGain(engine_.inputGain() + 0.2f); setState([] {}); },
                        }),
                    },
                }),
            });

            WidgetPtr folder_btn = gestureDetector({
                .child = tooltip(
                    container({
                        .color = dark ? 0x1AFFFFFF : 0x10000000,
                        .border_radius = BorderRadius::circular(14.0f),
                        .border = Border(dark ? 0x1FFFFFFF : 0x16000000, 1.0f),
                        .align = Alignment::Center,
                        .width = 28_px,
                        .height = 28_px,
                        .child = gfx::folderGlyph(theme.text, 14.0f),
                    }),
                    i18n::tr("Open Recordings Folder (Ctrl+O)"),
                    transparentTooltipStyle(theme)),
                .on_tap = []() { SoundEngine::openRecordingsFolder(); },
            });

            WidgetPtr controls_cluster = row({
                .align_items = Align::Center,
                .gap = 8.0f,
                .children = maybeMirror({preset_pill, gate_pill, gain_cluster, folder_btn}, rtl),
            });

            float cur_w = last_win_w_;
            if (App::instance()) {
                Size wsz = App::instance()->window().getSize();
                if (wsz.width > 300.0f) cur_w = wsz.width;
            }
            const float avail_w = std::max(300.0f, cur_w - 350.0f);

            auto make_drag_zone = []() -> WidgetPtr {
                GestureDetectorProps gp;
                gp.hit_test_behavior = HitTestBehavior::Opaque;
                gp.child = container(ContainerProps{.height = StyleValue::percent(100.0f)});
                gp.on_tap_down = [](const TapDownDetails& d) {
                    if (App::instance()) {
                        App::instance()->window().beginMove(d.global_position.x, d.global_position.y, 1);
                    }
                };
                gp.on_double_tap = []() {
                    if (App::instance()) {
                        auto& w = App::instance()->window();
                        w.setMaximized(!w.isMaximized());
                    }
                };
                return expanded({.child = std::make_shared<GestureDetector>(gp)});
            };

            WidgetPtr centered_bar = row({
                .align_items = Align::Center,
                .width = StyleValue::point(avail_w),
                .height = StyleValue::percent(100.0f),
                .children = {make_drag_zone(), controls_cluster, make_drag_zone()},
            });

            // ── Full-Window Backdrop + Floating Island Sidebar + Studio Deck ──
            WidgetPtr sidebar_w = std::make_shared<SidebarSpringWidget>(
                sidebar_pos_, 276.0f, buildRecordingsSidebar(theme));

            WidgetPtr stage_w = expanded({
                .child = buildStudioStage(theme),
            });

            WidgetPtr foreground = row({
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = maybeMirror({sidebar_w, stage_w}, rtl),
            });

            WidgetPtr body = Stack{
                .fit = StackFit::Expand,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = {
                    gfx::liveRecorderBackdrop(rec, paused, play, smooth_energy_, anim_time_, theme),
                    positioned({
                        .child = foreground,
                        .top = 0_px,
                        .right = 0_px,
                        .bottom = 0_px,
                        .left = 0_px,
                    }),
                },
            };

            return windowFrame({
                .window = App::instance() ? &App::instance()->window() : nullptr,
                .content = body,
                .titlebar_leading = leading,
                .titlebar_title_widget = centered_bar,
                .title = i18n::tr("Sound Recorder"),
                .border_color = dark ? 0x26FFFFFFu : 0x20000000u,
                .background_color = theme.background,
                .titlebar_background_color = Colors::Transparent,
                .titlebar_inactive_background_color = Colors::Transparent,
                .titlebar_height = 46.0f,
                .titlebar_style = TitleBarStyle::Sovereign,
            });
        });
    }

private:
    // ── Floating Island Recordings Library Sidebar ──

    WidgetPtr buildRecordingsSidebar(const ThemeData& theme) {
        const bool dark = theme.is_dark;
        const bool rtl  = i18n::is_rtl();
        const TextDirection dir = i18n::text_direction();
        const Color island_bg = dark ? 0x56101520 : 0xBCFFFFFF;
        const Color island_bd = dark ? 0x1EFFFFFF : 0x1A000000;

        std::vector<WidgetPtr> items;
        items.reserve(recordings_.size());

        for (size_t i = 0; i < recordings_.size(); ++i) {
            const auto& r = recordings_[i];
            const bool active = (r.path == selected_path_);
            const std::string sub = SoundEngine::formatDuration(r.duration_sec) + " • " + r.date_str;

            items.push_back(gestureDetector({
                .child = container({
                    .color = active ? theme_colors::withAlpha(theme.accent, dark ? 0.22f : 0.14f) : Colors::Transparent,
                    .border_radius = BorderRadius::circular(11.0f),
                    .border = Border(active ? theme_colors::withAlpha(theme.accent, 0.42f) : Colors::Transparent, 1.0f),
                    .width = StyleValue::percent(100.0f),
                    .padding = StyleInsets::only(8.0f, 10.0f, 8.0f, 6.0f),
                    .child = row({
                        .align_items = Align::Center,
                        .gap = 8.0f,
                        .children = maybeMirror({
                            container({
                                .color = active ? theme.accent : Colors::Transparent,
                                .border_radius = BorderRadius::circular(2.0f),
                                .width = 3_px,
                                .height = 28_px,
                            }),
                            expanded({
                                .child = column({
                                    .gap = 2.0f,
                                    .children = {
                                        makeEllipsisText(r.title, {
                                            .color = theme.text,
                                            .font_size = 12.5f,
                                            .font_weight = active ? FontWeight::Bold : FontWeight::Medium,
                                        }, TextAlign::Start, dir),
                                        makeEllipsisText(sub, {
                                            .color = theme.disabled_text,
                                            .font_size = 10.5f,
                                        }, TextAlign::Start, dir),
                                    },
                                }),
                            }),
                            gfx::miniWaveCanvas(r.waveform, active ? theme.accent : (dark ? 0x44FFFFFF : 0x33000000)),
                        }, rtl),
                    }),
                }),
                .on_tap = [this, path = r.path]() { selectRecording(path); },
            }));
        }

        if (items.empty()) {
            auto empty_txt = makeDirText(i18n::tr("No recordings yet.\nPress the red button to start."), {
                .color = theme.disabled_text,
                .font_size = 12.0f,
            }, dir);
            items.push_back(container({
                .align = Alignment::Center,
                .width = StyleValue::percent(100.0f),
                .padding = StyleInsets::symmetric(36.0f, 10.0f),
                .child = empty_txt,
            }));
        }

        return container({
            .width = StyleValue::point(276.0f),
            .height = StyleValue::percent(100.0f),
            .padding = StyleInsets::only(4.0f, 4.0f, 12.0f, 10.0f),
            .child = container({
                .color = island_bg,
                .border_radius = BorderRadius::circular(16.0f),
                .border = Border(island_bd, 1.0f),
                .clip_content = true,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .padding = StyleInsets::only(12.0f, 10.0f, 10.0f, 10.0f),
                .child = column({
                    .gap = 10.0f,
                    .width = StyleValue::percent(100.0f),
                    .height = StyleValue::percent(100.0f),
                    .children = {
                        row({
                            .justify_content = Justify::SpaceBetween,
                            .align_items = Align::Center,
                            .width = StyleValue::percent(100.0f),
                            .children = maybeMirror({
                                makeDirText(i18n::tr("RECORDINGS"), {.color = theme.disabled_text, .font_size = 10.5f, .font_weight = FontWeight::Bold}, dir),
                                text(std::to_string(recordings_.size()), {.color = theme.disabled_text, .font_size = 10.5f, .font_weight = FontWeight::Bold}),
                            }, rtl),
                        }),
                        expanded({
                            .child = scrollView({
                                .child = column({
                                    .gap = 3.0f,
                                    .width = StyleValue::percent(100.0f),
                                    .children = std::move(items),
                                }),
                            }),
                        }),
                    },
                }),
            }),
        });
    }

    // ── Studio Main Deck (Timer + Waveform Tape + Markers + VU Meter + Transport) ──

    WidgetPtr buildStudioStage(const ThemeData& theme) {
        const bool dark   = theme.is_dark;
        const bool rtl    = i18n::is_rtl();
        const TextDirection dir = i18n::text_direction();
        const Color card_bg = dark ? 0x56101520 : 0xBEFFFFFF;
        const Color card_bd = dark ? 0x1EFFFFFF : 0x18000000;

        const bool rec    = engine_.isRecording();
        const bool paused = engine_.isRecordingPaused();
        const bool play   = engine_.isPlaying();
        const bool loaded = engine_.isPlaybackLoaded();
        const RecordingItem* sel = selectedRecording();

        std::vector<WidgetPtr> sections;

        // 0. Toast banner
        if (!toast_msg_.empty()) {
            const Color tc = toast_err_ ? 0xFFEF4444u : theme.accent;
            sections.push_back(container({
                .color = theme_colors::withAlpha(tc, dark ? 0.24f : 0.14f),
                .border_radius = BorderRadius::circular(12.0f),
                .border = Border(theme_colors::withAlpha(tc, 0.48f), 1.0f),
                .width = StyleValue::percent(100.0f),
                .padding = StyleInsets::symmetric(8.0f, 14.0f),
                .child = makeEllipsisText(toast_msg_, {.color = theme.text, .font_size = 12.0f, .font_weight = FontWeight::Medium}, TextAlign::Start, dir),
            }));
        }

        // 1. Studio Status & Big Monospace Timer Card
        std::string badge_txt = i18n::tr("READY");
        Color badge_col = theme.disabled_text;
        if (rec && !paused)      { badge_txt = i18n::tr("● RECORDING"); badge_col = 0xFFEF4444; }
        else if (rec && paused)  { badge_txt = i18n::tr("❚❚ PAUSED");   badge_col = 0xFFF59E0B; }
        else if (play)           { badge_txt = i18n::tr("▶ PLAYING");   badge_col = 0xFF10B981; }
        else if (loaded)         { badge_txt = i18n::tr("❚❚ PAUSED");   badge_col = theme.accent; }

        std::string timer_str = "00:00.0";
        std::string sub_meta  = SoundEngine::presetLabel(preset_);
        if (rec) {
            timer_str = SoundEngine::formatDuration(engine_.recordingElapsed(), true);
        } else if (sel) {
            double pos = (loaded && engine_.playingPath() == sel->path) ? engine_.playbackPosition() : 0.0;
            timer_str = SoundEngine::formatDuration(pos, true) + " / " + SoundEngine::formatDuration(sel->duration_sec);
            sub_meta  = i18n::tr("{rate} kHz • {channels} • {size}", {
                {"rate", std::to_string(sel->sample_rate / 1000)},
                {"channels", sel->channels == 2 ? i18n::tr("Stereo") : i18n::tr("Mono")},
                {"size", sel->file_size_str},
            });
        }

        WidgetPtr title_area;
        if (!rec && sel) {
            if (renaming_) {
                const bool blink = std::fmod(anim_time_, 1.0) < 0.55;
                title_area = row({
                    .align_items = Align::Center,
                    .gap = 8.0f,
                    .children = maybeMirror({
                        container({
                            .color = dark ? 0x26000000 : 0x0E000000,
                            .border_radius = BorderRadius::circular(9.0f),
                            .border = Border(theme.accent, 1.0f),
                            .width = 240_px,
                            .padding = StyleInsets::symmetric(5.0f, 10.0f),
                            .child = makeEllipsisText(rename_buf_ + (blink ? "|" : ""), {.color = theme.text, .font_size = 13.0f}, TextAlign::Start, dir),
                        }),
                        gestureDetector({
                            .child = container({
                                .color = theme.accent,
                                .border_radius = BorderRadius::circular(8.0f),
                                .padding = StyleInsets::symmetric(5.0f, 10.0f),
                                .child = makeDirText(i18n::tr("Save"), {.color = 0xFFFFFFFF, .font_size = 11.5f, .font_weight = FontWeight::Bold}, dir),
                            }),
                            .on_tap = [this]() { commitRename(); },
                        }),
                    }, rtl),
                });
            } else {
                std::vector<WidgetPtr> title_row_kids = {
                    gestureDetector({
                        .child = tooltip(
                            makeEllipsisText(sel->title, {
                                .color = theme.text,
                                .font_size = 16.0f,
                                .font_weight = FontWeight::Bold,
                            }, TextAlign::Start, dir),
                            i18n::tr("Click to Rename"),
                            transparentTooltipStyle(theme)),
                        .on_tap = [this, t = sel->title]() {
                            setState([this, t]() { renaming_ = true; rename_buf_ = t; });
                        },
                    }),
                };
                if (confirm_delete_) {
                    title_row_kids.push_back(gestureDetector({
                        .child = container({
                            .color = 0xFFEF4444,
                            .border_radius = BorderRadius::circular(8.0f),
                            .padding = StyleInsets::symmetric(4.0f, 10.0f),
                            .child = makeDirText(i18n::tr("Confirm Delete"), {.color = 0xFFFFFFFF, .font_size = 11.0f, .font_weight = FontWeight::Bold}, dir),
                        }),
                        .on_tap = [this, p = sel->path]() { deleteSelected(p); },
                    }));
                    title_row_kids.push_back(gestureDetector({
                        .child = container({
                            .color = dark ? 0x18FFFFFF : 0x0E000000,
                            .border_radius = BorderRadius::circular(8.0f),
                            .padding = StyleInsets::symmetric(4.0f, 8.0f),
                            .child = makeDirText(i18n::tr("Cancel"), {.color = theme.text, .font_size = 11.0f}, dir),
                        }),
                        .on_tap = [this]() { setState([this]() { confirm_delete_ = false; }); },
                    }));
                } else {
                    title_row_kids.push_back(gestureDetector({
                        .child = tooltip(
                            container({
                                .color = theme_colors::withAlpha(0xFFEF4444, dark ? 0.18f : 0.12f),
                                .border_radius = BorderRadius::circular(8.0f),
                                .padding = StyleInsets::symmetric(4.0f, 7.0f),
                                .child = gfx::trashGlyph(0xFFEF4444, 13.0f),
                            }),
                            i18n::tr("Delete Recording"),
                            transparentTooltipStyle(theme)),
                        .on_tap = [this]() { setState([this]() { confirm_delete_ = true; }); },
                    }));
                }
                title_area = row({
                    .align_items = Align::Center,
                    .gap = 10.0f,
                    .children = maybeMirror(std::move(title_row_kids), rtl),
                });
            }
        } else {
            title_area = makeDirText(rec ? i18n::tr("New Studio Recording") : i18n::tr("Ready to Record"), {
                .color = theme.text,
                .font_size = 16.0f,
                .font_weight = FontWeight::Bold,
            }, dir);
        }

        sections.push_back(container({
            .color = card_bg,
            .border_radius = BorderRadius::circular(18.0f),
            .border = Border(card_bd, 1.0f),
            .width = StyleValue::percent(100.0f),
            .padding = StyleInsets::symmetric(16.0f, 20.0f),
            .child = column({
                .gap = 8.0f,
                .width = StyleValue::percent(100.0f),
                .children = {
                    row({
                        .justify_content = Justify::SpaceBetween,
                        .align_items = Align::Center,
                        .width = StyleValue::percent(100.0f),
                        .children = maybeMirror({
                            title_area,
                            container({
                                .color = theme_colors::withAlpha(badge_col, dark ? 0.22f : 0.14f),
                                .border_radius = BorderRadius::circular(10.0f),
                                .padding = StyleInsets::symmetric(4.0f, 10.0f),
                                .child = makeDirText(badge_txt, {.color = badge_col, .font_size = 10.5f, .font_weight = FontWeight::Bold}, dir),
                            }),
                        }, rtl),
                    }),
                    row({
                        .justify_content = Justify::SpaceBetween,
                        .align_items = Align::End,
                        .width = StyleValue::percent(100.0f),
                        .children = maybeMirror({
                            text(timer_str, {
                                .color = theme.text,
                                .font_size = 38.0f,
                                .font_weight = FontWeight::Bold,
                                .font_family = "monospace",
                            }),
                            makeDirText(sub_meta, {.color = theme.disabled_text, .font_size = 12.0f}, dir),
                        }, rtl),
                    }),
                },
            }),
        }));

        // 2. Interactive Studio Waveform Card + Chapter Markers
        std::vector<float>  wave_bars = rec ? engine_.liveWaveformSnapshot() : (sel ? sel->waveform : std::vector<float>{});
        std::vector<double> mks       = rec ? engine_.liveMarkersSnapshot()  : (sel ? sel->markers  : std::vector<double>{});
        double dur = rec ? engine_.recordingElapsed() : (sel ? sel->duration_sec : 0.0);
        float prog = 0.0f;
        if (!rec && sel && sel->duration_sec > 0.01 && loaded && engine_.playingPath() == sel->path) {
            prog = std::clamp(static_cast<float>(engine_.playbackPosition() / sel->duration_sec), 0.0f, 1.0f);
        }

        // Estimate waveform plot width for accurate click-to-seek
        float sb_w = 276.0f * std::clamp(sidebar_pos_, 0.0f, 1.0f);
        float est_wave_w = std::max(260.0f, last_win_w_ - sb_w - 64.0f);

        GestureDetectorProps wf_gp;
        wf_gp.hit_test_behavior = HitTestBehavior::Opaque;
        wf_gp.child = gfx::studioWaveformCanvas(wave_bars, mks, dur, prog, rec, paused, theme);
        wf_gp.on_tap_down = [this, est_wave_w, rec, sel](const TapDownDetails& d) {
            if (rec || !sel) return;
            float frac = std::clamp((d.local_position.x - 12.0f) / std::max(40.0f, est_wave_w - 24.0f), 0.0f, 1.0f);
            if (!engine_.isPlaybackLoaded() || engine_.playingPath() != sel->path) {
                std::string err;
                if (!engine_.playFile(sel->path, err)) {
                    showToast(err, true);
                    return;
                }
            }
            engine_.seekFraction(frac);
        };

        std::vector<WidgetPtr> wave_kids = {
            std::make_shared<GestureDetector>(wf_gp),
        };

        if (!mks.empty()) {
            std::vector<WidgetPtr> mk_pills;
            for (size_t i = 0; i < mks.size(); ++i) {
                double mt = mks[i];
                mk_pills.push_back(gestureDetector({
                    .child = container({
                        .color = theme_colors::withAlpha(0xFFF59E0B, dark ? 0.22f : 0.14f),
                        .border_radius = BorderRadius::circular(8.0f),
                        .padding = StyleInsets::symmetric(3.0f, 8.0f),
                        .child = text("⚑ " + SoundEngine::formatDuration(mt, true), {
                            .color = 0xFFF59E0B,
                            .font_size = 10.5f,
                            .font_weight = FontWeight::Bold,
                        }),
                    }),
                    .on_tap = [this, rec, sel, mt]() {
                        if (rec || !sel || sel->duration_sec <= 0.01) return;
                        if (!engine_.isPlaybackLoaded() || engine_.playingPath() != sel->path) {
                            std::string err;
                            if (!engine_.playFile(sel->path, err)) return;
                        }
                        engine_.seekFraction(mt / sel->duration_sec);
                    },
                }));
            }
            wave_kids.push_back(wrap({
                .gap = 6.0f,
                .width = StyleValue::percent(100.0f),
                .children = std::move(mk_pills),
            }));
        }

        sections.push_back(container({
            .color = card_bg,
            .border_radius = BorderRadius::circular(16.0f),
            .border = Border(card_bd, 1.0f),
            .width = StyleValue::percent(100.0f),
            .padding = StyleInsets::symmetric(12.0f, 16.0f),
            .child = column({
                .gap = 8.0f,
                .width = StyleValue::percent(100.0f),
                .children = std::move(wave_kids),
            }),
        }));

        // 3. Dual-Channel Studio VU Level Meter Card
        sections.push_back(container({
            .color = card_bg,
            .border_radius = BorderRadius::circular(14.0f),
            .border = Border(card_bd, 1.0f),
            .width = StyleValue::percent(100.0f),
            .padding = StyleInsets::symmetric(10.0f, 16.0f),
            .child = gfx::studioVuMeterCanvas(smooth_db_l_, smooth_db_r_, peak_db_l_, peak_db_r_, clipping_, theme),
        }));

        // 4. Studio Transport Console
        auto transportPill = [&](WidgetPtr content, std::string tip, std::function<void()> cb, bool accent_bg = false) -> WidgetPtr {
            WidgetPtr box = container({
                .color = accent_bg ? theme_colors::withAlpha(theme.accent, dark ? 0.24f : 0.14f)
                                   : (dark ? 0x1AFFFFFF : 0x10000000),
                .border_radius = BorderRadius::circular(18.0f),
                .border = Border(accent_bg ? theme_colors::withAlpha(theme.accent, 0.45f)
                                           : (dark ? 0x1FFFFFFF : 0x16000000), 1.0f),
                .align = Alignment::Center,
                .height = 38_px,
                .padding = StyleInsets::symmetric(0.0f, 14.0f),
                .child = std::move(content),
            });
            return gestureDetector({
                .child = tooltip(std::move(box), std::move(tip), transparentTooltipStyle(theme)),
                .on_tap = std::move(cb),
            });
        };

        WidgetPtr record_orb = gestureDetector({
            .child = tooltip(
                gfx::morphRecordButtonCanvas(rec_morph_, smooth_energy_, paused, anim_time_, theme, 72.0f),
                rec ? i18n::tr("Stop & Save Recording (Ctrl+R)") : i18n::tr("Start Recording (Ctrl+R)"),
                transparentTooltipStyle(theme)),
            .on_tap = [this]() { toggleRecord(); },
        });

        std::vector<WidgetPtr> deck_controls;
        if (rec) {
            deck_controls.push_back(transportPill(
                row({
                    .align_items = Align::Center,
                    .gap = 6.0f,
                    .children = maybeMirror({
                        paused ? gfx::playGlyph(theme.text, 12.0f) : gfx::pauseGlyph(theme.text, 12.0f),
                        makeDirText(paused ? i18n::tr("Resume") : i18n::tr("Pause"), {.color = theme.text, .font_size = 12.0f, .font_weight = FontWeight::Bold}, dir),
                    }, rtl),
                }),
                i18n::tr("Pause / Resume Capture (Space)"),
                [this]() { engine_.togglePauseRecording(); setState([] {}); },
                paused));
            deck_controls.push_back(record_orb);
            deck_controls.push_back(transportPill(
                row({
                    .align_items = Align::Center,
                    .gap = 6.0f,
                    .children = maybeMirror({
                        gfx::flagGlyph(0xFFF59E0B, 13.0f),
                        makeDirText(i18n::tr("Marker"), {.color = theme.text, .font_size = 12.0f, .font_weight = FontWeight::Bold}, dir),
                    }, rtl),
                }),
                i18n::tr("Drop Chapter Marker (M)"),
                [this]() {
                    engine_.addMarker();
                    showToast(i18n::tr("Chapter marker dropped at {time}", {
                        {"time", SoundEngine::formatDuration(engine_.recordingElapsed(), true)},
                    }), false);
                }));
        } else {
            char sp_buf[16];
            std::snprintf(sp_buf, sizeof(sp_buf), "%.2g×", engine_.playbackSpeed());

            deck_controls.push_back(transportPill(
                makeDirText(i18n::tr("−5s"), {.color = theme.text, .font_size = 12.0f, .font_weight = FontWeight::Bold}, dir),
                i18n::tr("Rewind 5 Seconds"),
                [this]() { engine_.skipSeconds(-5.0); }));
            deck_controls.push_back(transportPill(
                row({
                    .align_items = Align::Center,
                    .gap = 6.0f,
                    .children = maybeMirror({
                        play ? gfx::pauseGlyph(theme.accent, 13.0f) : gfx::playGlyph(theme.text, 13.0f),
                        makeDirText(play ? i18n::tr("Pause") : i18n::tr("Play"), {.color = play ? theme.accent : theme.text, .font_size = 12.0f, .font_weight = FontWeight::Bold}, dir),
                    }, rtl),
                }),
                i18n::tr("Play / Pause Selected Recording (Space)"),
                [this]() { togglePlayback(); },
                play));
            deck_controls.push_back(record_orb);
            deck_controls.push_back(transportPill(
                makeDirText(i18n::tr("+5s"), {.color = theme.text, .font_size = 12.0f, .font_weight = FontWeight::Bold}, dir),
                i18n::tr("Forward 5 Seconds"),
                [this]() { engine_.skipSeconds(5.0); }));
            deck_controls.push_back(transportPill(
                text(sp_buf, {.color = theme.text, .font_size = 12.0f, .font_weight = FontWeight::Bold}),
                i18n::tr("Cycle Playback Speed"),
                [this]() { cycleSpeed(); }));
        }

        sections.push_back(expanded({
            .child = container({
                .align = Alignment::Center,
                .width = StyleValue::percent(100.0f),
                .child = row({
                    .align_items = Align::Center,
                    .gap = 14.0f,
                    .children = std::move(deck_controls),
                }),
            }),
        }));

        return container({
            .width = StyleValue::percent(100.0f),
            .height = StyleValue::percent(100.0f),
            .padding = StyleInsets::only(6.0f, 18.0f, 14.0f, 12.0f),
            .child = column({
                .gap = 12.0f,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = std::move(sections),
            }),
        });
    }

    // ── Actions & Helpers ──

    const RecordingItem* selectedRecording() const {
        for (const auto& r : recordings_) {
            if (r.path == selected_path_) return &r;
        }
        return nullptr;
    }

    GlobalMenuState currentMenuState() const {
        GlobalMenuState s;
        s.show_sidebar = show_sidebar_;
        s.noise_gate   = engine_.noiseGate();
        s.preset_mode  = static_cast<int>(preset_);
        s.theme_mode   = theme_mode_;
        s.locale_tag   = i18n::current_tag();
        return s;
    }

    void showToast(const std::string& msg, bool err) {
        setState([this, msg, err]() {
            toast_msg_   = msg;
            toast_err_   = err;
            toast_timer_ = 4.0f;
        });
    }

    void refreshLibrary(const std::string& select_after = "") {
        recordings_ = SoundEngine::listRecordings();
        if (!select_after.empty()) {
            selected_path_ = select_after;
        } else if (selected_path_.empty() && !recordings_.empty()) {
            selected_path_ = recordings_.front().path;
        } else {
            bool exists = false;
            for (const auto& r : recordings_) if (r.path == selected_path_) exists = true;
            if (!exists) selected_path_ = recordings_.empty() ? "" : recordings_.front().path;
        }
    }

    void selectRecording(const std::string& path) {
        if (engine_.isRecording()) return;
        if (path != selected_path_) {
            engine_.stopPlayback();
            setState([this, path]() {
                selected_path_  = path;
                renaming_       = false;
                confirm_delete_ = false;
            });
        }
    }

    void toggleRecord() {
        if (engine_.isRecording()) {
            std::string saved = engine_.stopRecording();
            refreshLibrary(saved);
            showToast(i18n::tr("Recording saved to ~/Recordings"), false);
        } else {
            std::string err;
            if (!engine_.startRecording(preset_, err)) {
                showToast(err, true);
            } else {
                setState([this]() {
                    renaming_       = false;
                    confirm_delete_ = false;
                });
            }
        }
    }

    void togglePlayback() {
        if (engine_.isRecording()) return;
        const RecordingItem* sel = selectedRecording();
        if (!sel) {
            showToast(i18n::tr("No recording selected to play."), true);
            return;
        }
        if (engine_.isPlaybackLoaded() && engine_.playingPath() == sel->path) {
            engine_.togglePlayPause();
            setState([] {});
        } else {
            std::string err;
            if (!engine_.playFile(sel->path, err)) {
                showToast(err, true);
            } else {
                setState([] {});
            }
        }
    }

    void cycleSpeed() {
        static constexpr float kSpeeds[5] = {0.75f, 1.0f, 1.25f, 1.5f, 2.0f};
        float cur = engine_.playbackSpeed();
        int idx = 1;
        for (int i = 0; i < 5; ++i) {
            if (std::abs(cur - kSpeeds[i]) < 0.05f) { idx = (i + 1) % 5; break; }
        }
        engine_.setPlaybackSpeed(kSpeeds[idx]);
        setState([] {});
    }

    void commitRename() {
        if (!renaming_) return;
        std::string new_path;
        if (SoundEngine::renameRecording(selected_path_, rename_buf_, new_path)) {
            if (engine_.playingPath() == selected_path_) engine_.stopPlayback();
            renaming_ = false;
            rename_buf_.clear();
            refreshLibrary(new_path);
            showToast(i18n::tr("Recording renamed."), false);
        } else {
            showToast(i18n::tr("Invalid name or file already exists."), true);
        }
    }

    void deleteSelected(const std::string& path) {
        if (engine_.playingPath() == path) engine_.stopPlayback();
        if (SoundEngine::deleteRecording(path)) {
            confirm_delete_ = false;
            refreshLibrary();
            showToast(i18n::tr("Recording deleted."), false);
        } else {
            showToast(i18n::tr("Could not delete recording."), true);
        }
    }

    void toggleSidebar() {
        setState([this]() { show_sidebar_ = !show_sidebar_; });
        menu_exporter_.sync_state(currentMenuState());
    }

    void processMenuActions() {
        auto actions = menu_exporter_.take_pending_actions();
        for (auto act : actions) {
            switch (act) {
                case GlobalMenuAction::ToggleRecord: toggleRecord(); break;
                case GlobalMenuAction::OpenFolder:   SoundEngine::openRecordingsFolder(); break;
                case GlobalMenuAction::QuitApp:
                    if (App::instance()) App::instance()->quit();
                    break;
                case GlobalMenuAction::ToggleSidebar: toggleSidebar(); break;
                case GlobalMenuAction::ToggleNoiseGate:
                    engine_.setNoiseGate(!engine_.noiseGate());
                    setState([] {});
                    menu_exporter_.sync_state(currentMenuState());
                    break;
                case GlobalMenuAction::PresetStudio:
                    if (!engine_.isRecording()) { setState([this]() { preset_ = QualityPreset::StudioStereo; }); menu_exporter_.sync_state(currentMenuState()); }
                    break;
                case GlobalMenuAction::PresetVoice:
                    if (!engine_.isRecording()) { setState([this]() { preset_ = QualityPreset::VoiceMono; }); menu_exporter_.sync_state(currentMenuState()); }
                    break;
                case GlobalMenuAction::PresetHiRes:
                    if (!engine_.isRecording()) { setState([this]() { preset_ = QualityPreset::HiResStereo; }); menu_exporter_.sync_state(currentMenuState()); }
                    break;
                case GlobalMenuAction::ThemeSystem:
                    theme_mode_ = 0; ThemeManager::setMode(ThemeMode::System); menu_exporter_.sync_state(currentMenuState()); break;
                case GlobalMenuAction::ThemeLight:
                    theme_mode_ = 1; ThemeManager::setMode(ThemeMode::Light); menu_exporter_.sync_state(currentMenuState()); break;
                case GlobalMenuAction::ThemeDark:
                    theme_mode_ = 2; ThemeManager::setMode(ThemeMode::Dark); menu_exporter_.sync_state(currentMenuState()); break;
                case GlobalMenuAction::ThemeLive:
                    theme_mode_ = 3; ThemeManager::setMode(ThemeMode::Live); menu_exporter_.sync_state(currentMenuState()); break;
                default: break;
            }
        }
    }

    // ── State Members ──
    SoundEngine        engine_;
    GlobalMenuExporter menu_exporter_;

    std::chrono::steady_clock::time_point last_tick_{};
    double anim_time_   = 0.0;
    SlotId key_slot_    = 0;
    SlotId text_slot_   = 0;
    SlotId locale_slot_ = 0;
    size_t frame_cb_    = 0;
    float  last_win_w_  = 1060.0f;
    float  blink_accum_ = 0.0f;

    // Animations
    bool  show_sidebar_  = true;
    float sidebar_pos_   = 1.0f;
    float sidebar_vel_   = 0.0f;
    float rec_morph_     = 0.0f;
    float smooth_db_l_   = -60.0f;
    float smooth_db_r_   = -60.0f;
    float peak_db_l_     = -60.0f;
    float peak_db_r_     = -60.0f;
    float smooth_energy_ = 0.0f;
    bool  clipping_      = false;

    // Library & UI state
    std::vector<RecordingItem> recordings_;
    std::string   selected_path_;
    QualityPreset preset_         = QualityPreset::StudioStereo;
    int           theme_mode_     = 0;
    bool          renaming_       = false;
    std::string   rename_buf_;
    bool          confirm_delete_ = false;

    std::string toast_msg_;
    bool        toast_err_   = false;
    float       toast_timer_ = 0.0f;
};

} // namespace

std::unique_ptr<State> RecorderApp::createState() {
    return std::make_unique<RecorderAppState>();
}

} // namespace vrec


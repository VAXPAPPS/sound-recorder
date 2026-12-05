#pragma once
/// @file recorder_canvas.hpp
/// @brief 60fps Studio Skia GPU live waveform tape, dual-channel VU meter with peak hold,
///        audio-reactive morphing record button, and vector icons for VAXP Sound Recorder.

#include "enki/app/theme.hpp"
#include "enki/rendering/canvas.hpp"
#include "enki/rendering/color.hpp"
#include "enki/rendering/paint.hpp"
#include "enki/rendering/path.hpp"
#include "enki/widgets/detail/canvas_painter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace vrec::gfx {

using namespace enki;

inline Paint makeFill(Color c) {
    Paint p;
    p.setAntiAlias(true);
    p.setStyle(PaintStyle::Fill);
    p.setColor(c);
    return p;
}

inline Paint makeStroke(Color c, float w = 1.45f) {
    Paint p;
    p.setAntiAlias(true);
    p.setStyle(PaintStyle::Stroke);
    p.setStrokeWidth(w);
    p.setStrokeCap(StrokeCap::Round);
    p.setStrokeJoin(StrokeJoin::Round);
    p.setColor(c);
    return p;
}

// ── 1. Full-Window 60fps Audio-Reactive Studio Backdrop ──

inline WidgetPtr liveRecorderBackdrop(bool recording, bool paused, bool playing,
                                      float energy, double t, const ThemeData& theme) {
    return detail::canvasPainter({
        .painter = [recording, paused, playing, energy, t, theme](Canvas& c, Size sz) {
            if (sz.width <= 4.0f || sz.height <= 4.0f) return;
            const bool dark = theme.is_dark;
            const Rect full{0.0f, 0.0f, sz.width, sz.height};

            Color aura = theme.accent;
            if (recording && !paused) aura = 0xFFEF4444;
            else if (recording)       aura = 0xFFF59E0B;
            else if (playing)         aura = 0xFF10B981;

            Paint bg;
            bg.setAntiAlias(true);
            bg.setShader(Gradient::linear(
                Point{sz.width * 0.5f, 0.0f}, Point{sz.width * 0.5f, sz.height},
                {Colors::Transparent,
                 theme_colors::withAlpha(aura, dark ? (0.14f + energy * 0.10f) : (0.07f + energy * 0.05f)),
                 theme_colors::withAlpha(aura, dark ? 0.05f : 0.02f)},
                {0.0f, 0.44f, 1.0f}));
            c.drawRect(full, bg);

            if (recording || playing) {
                float r = (150.0f + energy * 95.0f) * (1.0f + 0.04f * std::sin(static_cast<float>(t) * 2.2f));
                Point orb{sz.width * 0.62f, sz.height * 0.44f};
                Paint glow;
                glow.setAntiAlias(true);
                glow.setShader(Gradient::radial(
                    orb, r,
                    {theme_colors::withAlpha(aura, dark ? 0.22f : 0.13f), Colors::Transparent},
                    {0.0f, 1.0f}));
                c.drawCircle(orb, r, glow);
            }
        },
        .width  = StyleValue::percent(100.0f),
        .height = StyleValue::percent(100.0f),
    });
}

// ── 2. Studio Mirror Waveform Tape + Playhead + Chapter Markers ──

inline WidgetPtr studioWaveformCanvas(const std::vector<float>& bars,
                                      const std::vector<double>& markers,
                                      double duration_sec, float progress,
                                      bool recording, bool paused,
                                      const ThemeData& theme) {
    return detail::canvasPainter({
        .painter = [bars, markers, duration_sec, progress, recording, paused, theme](Canvas& c, Size sz) {
            if (sz.width <= 24.0f || sz.height <= 24.0f) return;
            const bool dark = theme.is_dark;
            const float cy  = sz.height * 0.5f;
            const float pad_x = 12.0f;
            const float plot_w = sz.width - pad_x * 2.0f;
            const float max_half_h = (sz.height - 28.0f) * 0.5f;

            // Subtle studio grid lines
            const Color grid_c = dark ? 0x12FFFFFF : 0x10000000;
            c.drawLine(Point{pad_x, cy}, Point{sz.width - pad_x, cy}, makeStroke(grid_c, 1.0f));
            for (int i = 1; i < 8; ++i) {
                float gx = pad_x + (plot_w * static_cast<float>(i)) / 8.0f;
                c.drawLine(Point{gx, 10.0f}, Point{gx, sz.height - 10.0f}, makeStroke(grid_c, 0.8f));
            }

            const size_t n = bars.empty() ? 96u : bars.size();
            const float step = plot_w / static_cast<float>(n);
            const float bar_w = std::clamp(step * 0.62f, 2.0f, 6.0f);

            const Color active_col = recording ? (paused ? 0xFFF59E0B : 0xFFEF4444) : theme.accent;
            const Color idle_col   = dark ? 0x2EFFFFFF : 0x26000000;

            const float play_x = pad_x + std::clamp(progress, 0.0f, 1.0f) * plot_w;

            for (size_t i = 0; i < n; ++i) {
                float amp = bars.empty() ? 0.06f : std::clamp(bars[i], 0.04f, 1.0f);
                float h   = std::max(3.0f, amp * max_half_h);
                float bx  = pad_x + static_cast<float>(i) * step + (step - bar_w) * 0.5f;

                Color bc = idle_col;
                if (recording) {
                    float fade = 0.35f + 0.65f * (static_cast<float>(i + 1) / static_cast<float>(n));
                    bc = theme_colors::withAlpha(active_col, fade);
                } else if (bx <= play_x) {
                    bc = active_col;
                }

                c.drawRRect(Rect{bx, cy - h, bar_w, h * 2.0f}, BorderRadius::circular(bar_w * 0.5f), makeFill(bc));
            }

            // Chapter marker diamond pins
            if (!recording && duration_sec > 0.05 && !markers.empty()) {
                for (double m : markers) {
                    float f = std::clamp(static_cast<float>(m / duration_sec), 0.0f, 1.0f);
                    float mx = pad_x + f * plot_w;
                    c.drawLine(Point{mx, 10.0f}, Point{mx, sz.height - 10.0f},
                               makeStroke(theme_colors::withAlpha(0xFFF59E0B, 0.65f), 1.3f));
                    Path dia;
                    dia.moveTo(mx, 4.0f);
                    dia.lineTo(mx + 4.5f, 9.0f);
                    dia.lineTo(mx, 14.0f);
                    dia.lineTo(mx - 4.5f, 9.0f);
                    dia.close();
                    c.drawPath(dia, makeFill(0xFFF59E0B));
                }
            }

            // Glowing playhead / live recording head
            if (recording) {
                float rx = sz.width - pad_x;
                c.drawLine(Point{rx, 8.0f}, Point{rx, sz.height - 8.0f}, makeStroke(active_col, 2.0f));
                c.drawCircle(Point{rx, 8.0f}, 3.5f, makeFill(active_col));
            } else if (!bars.empty()) {
                c.drawLine(Point{play_x, 8.0f}, Point{play_x, sz.height - 8.0f}, makeStroke(theme.text, 2.0f));
                c.drawCircle(Point{play_x, 8.0f}, 3.8f, makeFill(theme.accent));
            }
        },
        .width  = StyleValue::percent(100.0f),
        .height = StyleValue::point(156.0f),
    });
}

// ── 3. Dual-Channel Studio LED VU Meter with Peak-Hold Ballistics ──

inline WidgetPtr studioVuMeterCanvas(float db_l, float db_r, float peak_l, float peak_r,
                                     bool clipping, const ThemeData& theme) {
    return detail::canvasPainter({
        .painter = [db_l, db_r, peak_l, peak_r, clipping, theme](Canvas& c, Size sz) {
            if (sz.width <= 40.0f) return;
            const bool dark = theme.is_dark;
            const int segs = 32;
            const float label_w = 18.0f;
            const float db_w    = 52.0f;
            const float bar_x   = label_w;
            const float bar_w   = std::max(40.0f, sz.width - label_w - db_w);
            const float gap     = 2.0f;
            const float seg_w   = (bar_w - gap * (segs - 1)) / static_cast<float>(segs);

            auto dbToNorm = [](float db) {
                return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
            };

            auto drawChannel = [&](const char* lbl, float db, float peak_db, float y) {
                const float h = 8.0f;
                c.drawText(lbl, Point{0.0f, y + h - 0.5f}, makeFill(theme.disabled_text), 10.0f, nullptr, true);

                float norm = dbToNorm(db);
                float pnorm = dbToNorm(peak_db);
                int lit = static_cast<int>(std::round(norm * static_cast<float>(segs)));
                int peak_idx = static_cast<int>(std::round(pnorm * static_cast<float>(segs - 1)));

                for (int i = 0; i < segs; ++i) {
                    float sx = bar_x + static_cast<float>(i) * (seg_w + gap);
                    float frac = static_cast<float>(i) / static_cast<float>(segs - 1);
                    Color seg_col = (frac < 0.72f) ? 0xFF10B981 : (frac < 0.88f ? 0xFFF59E0B : 0xFFEF4444);
                    bool is_on   = (i < lit);
                    bool is_peak = (peak_db > -58.0f && i == peak_idx);
                    Color draw_c = (is_on || is_peak) ? seg_col : (dark ? 0x14FFFFFF : 0x12000000);
                    c.drawRRect(Rect{sx, y, seg_w, h}, BorderRadius::circular(2.0f), makeFill(draw_c));
                }

                char buf[20];
                if (db <= -59.5f) std::snprintf(buf, sizeof(buf), "-∞ dB");
                else              std::snprintf(buf, sizeof(buf), "%.0f dB", db);
                c.drawText(buf, Point{bar_x + bar_w + 8.0f, y + h - 0.5f},
                           makeFill(clipping ? 0xFFEF4444 : theme.disabled_text), 10.0f, "monospace", clipping);
            };

            drawChannel("L", db_l, peak_l, 4.0f);
            drawChannel("R", db_r, peak_r, 18.0f);
        },
        .width  = StyleValue::percent(100.0f),
        .height = StyleValue::point(32.0f),
    });
}

// ── 4. 60fps Audio-Reactive Morphing Record / Stop Button ──

inline WidgetPtr morphRecordButtonCanvas(float morph_p, float energy, bool paused,
                                         double t, const ThemeData& theme, float size = 68.0f) {
    return detail::canvasPainter({
        .painter = [morph_p, energy, paused, t, theme](Canvas& c, Size sz) {
            const float cx = sz.width * 0.5f;
            const float cy = sz.height * 0.5f;
            const float r  = std::min(sz.width, sz.height) * 0.42f;
            const float m  = std::clamp(morph_p, 0.0f, 1.0f);

            // Expanding audio-reactive pulse ring while actively recording
            if (m > 0.1f && !paused) {
                float ph = std::fmod(static_cast<float>(t) * 0.9f, 1.0f);
                float pr = r + ph * (12.0f + energy * 14.0f);
                float pa = (1.0f - ph) * 0.55f * m;
                c.drawCircle(Point{cx, cy}, pr, makeStroke(theme_colors::withAlpha(0xFFEF4444, pa), 2.0f));
            }

            // Outer metallic ring
            c.drawCircle(Point{cx, cy}, r, makeStroke(theme.is_dark ? 0x44FFFFFF : 0x33000000, 2.2f));

            // Inner morphing shape: Circle (r * 0.74) <-> Rounded Square (r * 0.44, radius 5px)
            const float inner_half = r * (0.74f - 0.30f * m);
            const float corner_rad = inner_half * (1.0f - m) + 5.5f * m;
            const Color fill_c     = paused ? 0xFFF59E0B : 0xFFEF4444;

            c.drawCircleShadow(Point{cx, cy}, inner_half, theme_colors::withAlpha(fill_c, 0.50f), 10.0f);
            c.drawRRect(Rect{cx - inner_half, cy - inner_half, inner_half * 2.0f, inner_half * 2.0f},
                        BorderRadius::circular(corner_rad), makeFill(fill_c));
        },
        .width  = StyleValue::point(size),
        .height = StyleValue::point(size),
    });
}

// ── Mini Waveform Preview for Sidebar Items ──

inline WidgetPtr miniWaveCanvas(const std::vector<float>& bars, Color col, float w = 44.0f, float h = 18.0f) {
    return detail::canvasPainter({
        .painter = [bars, col](Canvas& c, Size sz) {
            const int n = 12;
            const float step = sz.width / static_cast<float>(n);
            const float cy   = sz.height * 0.5f;
            for (int i = 0; i < n; ++i) {
                float amp = 0.25f;
                if (!bars.empty()) {
                    size_t idx = (static_cast<size_t>(i) * bars.size()) / static_cast<size_t>(n);
                    amp = std::clamp(bars[std::min(idx, bars.size() - 1)], 0.12f, 1.0f);
                }
                float bh = std::max(2.0f, amp * (sz.height * 0.45f));
                c.drawRRect(Rect{i * step + 0.5f, cy - bh, std::max(1.8f, step - 1.4f), bh * 2.0f},
                            BorderRadius::circular(1.0f), makeFill(col));
            }
        },
        .width  = StyleValue::point(w),
        .height = StyleValue::point(h),
    });
}

// ── Vector Toolbar & Transport Icons ──

inline WidgetPtr sidebarGlyph(Color color, float size = 15.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Rect r{1.5f, 2.5f, sz.width - 3.0f, sz.height - 5.0f};
            c.drawRRect(r, BorderRadius::circular(2.5f), makeStroke(color, 1.35f));
            float sx = r.x + r.width * 0.36f;
            c.drawLine(Point{sx, r.y}, Point{sx, r.bottom()}, makeStroke(color, 1.35f));
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr folderGlyph(Color color, float size = 14.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Path p;
            const float w = sz.width, h = sz.height;
            p.moveTo(w * 0.12f, h * 0.26f);
            p.lineTo(w * 0.40f, h * 0.26f);
            p.lineTo(w * 0.50f, h * 0.38f);
            p.lineTo(w * 0.88f, h * 0.38f);
            p.lineTo(w * 0.88f, h * 0.80f);
            p.lineTo(w * 0.12f, h * 0.80f);
            p.close();
            c.drawPath(p, makeStroke(color, 1.35f));
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr flagGlyph(Color color, float size = 14.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Paint p = makeStroke(color, 1.4f);
            c.drawLine(Point{sz.width * 0.26f, sz.height * 0.16f}, Point{sz.width * 0.26f, sz.height * 0.86f}, p);
            Path fl;
            fl.moveTo(sz.width * 0.26f, sz.height * 0.20f);
            fl.lineTo(sz.width * 0.80f, sz.height * 0.34f);
            fl.lineTo(sz.width * 0.26f, sz.height * 0.52f);
            fl.close();
            c.drawPath(fl, makeFill(color));
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr playGlyph(Color color, float size = 14.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Path p;
            p.moveTo(sz.width * 0.28f, sz.height * 0.16f);
            p.lineTo(sz.width * 0.82f, sz.height * 0.50f);
            p.lineTo(sz.width * 0.28f, sz.height * 0.84f);
            p.close();
            c.drawPath(p, makeFill(color));
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr pauseGlyph(Color color, float size = 14.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Paint p = makeFill(color);
            c.drawRRect(Rect{sz.width * 0.24f, sz.height * 0.18f, sz.width * 0.18f, sz.height * 0.64f},
                        BorderRadius::circular(1.5f), p);
            c.drawRRect(Rect{sz.width * 0.58f, sz.height * 0.18f, sz.width * 0.18f, sz.height * 0.64f},
                        BorderRadius::circular(1.5f), p);
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr trashGlyph(Color color, float size = 13.5f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Paint p = makeStroke(color, 1.3f);
            c.drawLine(Point{sz.width * 0.20f, sz.height * 0.28f}, Point{sz.width * 0.80f, sz.height * 0.28f}, p);
            c.drawLine(Point{sz.width * 0.38f, sz.height * 0.16f}, Point{sz.width * 0.62f, sz.height * 0.16f}, p);
            c.drawRRect(Rect{sz.width * 0.26f, sz.height * 0.28f, sz.width * 0.48f, sz.height * 0.56f},
                        BorderRadius::circular(2.0f), p);
            c.drawLine(Point{sz.width * 0.42f, sz.height * 0.42f}, Point{sz.width * 0.42f, sz.height * 0.72f}, p);
            c.drawLine(Point{sz.width * 0.58f, sz.height * 0.42f}, Point{sz.width * 0.58f, sz.height * 0.72f}, p);
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

} // namespace vrec::gfx


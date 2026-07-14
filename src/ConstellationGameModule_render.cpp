/*
 * Constellation Game Plugin for Stellarium
 * Copyright (C) 2026 akinshchikov
 *
 * Rendering for sky overlays, path visualization, and HUD text.
 */

#include "StelCore.hpp"
#include "StelPainter.hpp"
#include "StelProjector.hpp"

#include "ConstellationGameModule.hpp"
#include "GameStateModel.hpp"

#include <QFontMetrics>
#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

// ---- Rendering constants ------------------------------------------------
namespace {
// Marker radii in screen pixels (design/logical pixels — see scaleFont()
// comment below for why these get multiplied by a device-pixel ratio before
// use).
constexpr float kCurrentRadius = 24.f;
constexpr float kLegalMoveRadius = 16.f;
constexpr float kReachableRadius = 8.f;
constexpr float kDisconnRadius = 6.f;
constexpr float kTargetRadius = 22.f;
constexpr float kPathDotRadius = 5.f;

// Colors (r, g, b)
constexpr float kColCurrent[] = {0.95f, 1.0f, 1.0f};
constexpr float kColWin[] = {0.25f, 1.0f, 0.45f};
constexpr float kColLoss[] = {1.0f, 0.35f, 0.3f};
constexpr float kColUnknown[] = {1.0f, 0.9f, 0.15f};
constexpr float kColReachable[] = {0.55f, 0.72f, 1.0f};
constexpr float kColVisited[] = {0.8f, 0.58f,
                                 1.0f}; // neutral/start marker color
constexpr float kColBlocked[] = {1.0f, 0.38f,
                                 0.28f}; // brighter red for blocked
constexpr float kColDisconn[] = {0.58f, 0.6f, 0.68f};
constexpr float kColTarget[] = {1.0f, 0.85f, 0.0f};
constexpr float kColEdgeBg[] = {0.36f, 0.46f, 0.78f};
constexpr float kColPath[] = {0.86f, 0.68f,
                              1.0f}; // path connector / "Path:" label color
constexpr float kColSetup[] = {1.0f, 1.0f,
                               0.3f}; // setup highlight — bright yellow
// Per-player colors, reused everywhere a move/position needs to be
// attributed to a specific player: turn indicator, sky path, visited
// markers, and the HUD "Path:" list.
constexpr float kColPlayer1[] = {0.3f, 0.8f, 1.0f}; // cyan-blue
constexpr float kColPlayer2[] = {1.0f, 0.6f, 0.2f}; // orange

// Vertex label readability tuning
constexpr float kVertexLabelScale = 0.9f;
constexpr float kVertexLabelBrightness =
    1.35f; // preserve hue, boost toward white
constexpr int kVertexLabelOutlinePx = 2;
constexpr float kVertexLabelOffsetX = 8.f;
constexpr float kVertexLabelOffsetY = 6.f;

struct RgbColor {
  float r;
  float g;
  float b;
};

inline float clamp01(float v) { return std::clamp(v, 0.f, 1.f); }

// StelProjector::getViewportWidth/Height() report device pixels, but our
// pixel-size constants (fonts, radii, offsets) were tuned in design pixels.
// On HiDPI/Retina displays devicePixelsPerPixel > 1, so every such constant
// must be scaled or the HUD ends up a fraction of its intended size (see
// e.g. the Scenery3d/Satellite plugins in Stellarium core, which do the
// same via getDevicePixelsPerPixel()).
inline QFont scaleFont(const QFont &base, float dpr) {
  QFont f = base;
  f.setPixelSize(
      std::max(1, static_cast<int>(std::lround(base.pixelSize() * dpr))));
  return f;
}

// StelPainter::drawText() rasterizes each string into its own glyph texture
// and internally multiplies currentFont.pixelSize() by
// prj->getDevicePixelsPerPixel() AGAIN (see StelPainter::getTextTexture()).
// Since scaleFont() above already produces a dpr-scaled font (used for our
// own QFontMetrics wrap/position math, which operates in device-pixel
// space), handing that same font straight to painter.setFont() double-
// applies dpr — text renders far wider than measured, which is invisible
// for a couple of words but compounds into severe overlap across a long
// wrapped list (e.g. the HUD path list). Divide back out here so the
// *rendered* size matches what scaleFont()'s metrics predicted.
inline void setPainterFont(StelPainter &painter, const QFont &scaledFont,
                           float dpr) {
  QFont f = scaledFont;
  f.setPixelSize(std::max(
      1, static_cast<int>(std::lround(scaledFont.pixelSize() / dpr))));
  painter.setFont(f);
}

// moveHistory_[0] is the starting vertex (no mover). moveHistory_[k] for
// k>=1 is the vertex reached by the k-th move, alternating players
// starting with player 1. Returns 0 for the start (neutral), else 1 or 2.
inline int moverForHistoryIndex(int idx) {
  if (idx <= 0)
    return 0;
  return (idx % 2 == 1) ? 1 : 2;
}

inline const float *playerMoveColor(int mover) {
  if (mover == 1)
    return kColPlayer1;
  if (mover == 2)
    return kColPlayer2;
  return kColVisited; // neutral (start vertex)
}

inline RgbColor boostVertexLabelColor(const float *col) {
  const float whiteBlend = clamp01((kVertexLabelBrightness - 1.f) * 0.7f);
  auto boost = [whiteBlend](float c) {
    const float scaled = clamp01(c * kVertexLabelBrightness);
    return clamp01(scaled + (1.f - scaled) * whiteBlend);
  };
  return {boost(col[0]), boost(col[1]), boost(col[2])};
}

inline void drawOutlinedVertexLabel(StelPainter &painter, float x, float y,
                                    const QString &text, const QFont &font,
                                    const float *baseColor, float alpha,
                                    float dpr) {
  if (text.isEmpty())
    return;

  setPainterFont(painter, font, dpr);
  const RgbColor c = boostVertexLabelColor(baseColor);
  const float a = clamp01(alpha);
  const float outlineA = clamp01(std::max(0.72f, a * 0.9f));
  const float shadowA = clamp01(std::max(0.78f, a * 0.95f));
  const float o = static_cast<float>(kVertexLabelOutlinePx) * dpr;

  // Shadow (slightly offset) for starfield contrast.
  painter.setColor(0.f, 0.f, 0.f, shadowA);
  painter.drawText(x + o, y + o, text);

  // 8-way outline. Fixed offsets avoid heap allocations in the draw loop.
  painter.setColor(0.f, 0.f, 0.f, outlineA);
  painter.drawText(x - o, y, text);
  painter.drawText(x + o, y, text);
  painter.drawText(x, y - o, text);
  painter.drawText(x, y + o, text);
  painter.drawText(x - o, y - o, text);
  painter.drawText(x + o, y - o, text);
  painter.drawText(x - o, y + o, text);
  painter.drawText(x + o, y + o, text);

  painter.setColor(c.r, c.g, c.b, a);
  painter.drawText(x, y, text);
}
} // namespace

// ---- Font setup / update / drawing -------------------------------------

ConstellationGameModule::ConstellationGameModule() {
  setObjectName("ConstellationGame");
  fontLarge_.setPixelSize(26);
  fontSmall_.setPixelSize(18);

  // Vertex labels are intentionally larger than the HUD font and use a
  // separate style so readability tweaks stay local to map rendering.
  fontVertexLabel_ = fontSmall_;
  fontVertexLabel_.setPixelSize(static_cast<int>(
      std::lround(fontSmall_.pixelSize() * kVertexLabelScale)));
  fontVertexLabel_.setBold(true);

  fontVertexLabelCurrent_ = fontVertexLabel_;
  fontVertexLabelCurrent_.setPixelSize(fontVertexLabel_.pixelSize() + 4);
  fontVertexLabelCurrent_.setBold(true);
}

ConstellationGameModule::~ConstellationGameModule() = default;

void ConstellationGameModule::update(double deltaTime) {
  hoverPulse_ += static_cast<float>(deltaTime) * 2.5f;
  if (hoverPulse_ > 2.f * static_cast<float>(M_PI))
    hoverPulse_ -= 2.f * static_cast<float>(M_PI);
}

// ---- Drawing -----------------------------------------------------------

void ConstellationGameModule::draw(StelCore *core) {
  if (!enabled_)
    return;
  drawSkyOverlay(core);
  drawHUD(core);
  drawControlsLegend(core);
}

void ConstellationGameModule::drawSkyOverlay(StelCore *core) {
  if (!graph_)
    return;

  const StelProjectorP prj = core->getProjection(StelCore::FrameJ2000);
  StelPainter painter(prj);
  painter.setBlending(true);

  const float dpr = static_cast<float>(prj->getDevicePixelsPerPixel());
  const float kCurrentRadius = ::kCurrentRadius * dpr;
  const float kLegalMoveRadius = ::kLegalMoveRadius * dpr;
  const float kReachableRadius = ::kReachableRadius * dpr;
  const float kDisconnRadius = ::kDisconnRadius * dpr;
  const float kTargetRadius = ::kTargetRadius * dpr;
  const float kVertexLabelOffsetX = ::kVertexLabelOffsetX * dpr;
  const float kVertexLabelOffsetY = ::kVertexLabelOffsetY * dpr;
  const QFont fontLargeS = scaleFont(fontLarge_, dpr);
  const QFont fontSmallS = scaleFont(fontSmall_, dpr);
  // Vertex labels dominated the sky view at full size — knock them down
  // further on top of the already-reduced kVertexLabelScale.
  const QFont fontVertexLabelS = scaleFont(fontVertexLabel_, dpr * 0.9f);
  const QFont fontVertexLabelCurrentS =
      scaleFont(fontVertexLabelCurrent_, dpr * 0.9f);

  const int n = static_cast<int>(graph_->vertex_names_.size());
  const float pulse = 0.5f + 0.5f * std::sin(hoverPulse_);

  // ---- Setup mode ----
  if (setupStep_ != SetupStep::None) {
    // Draw all constellation dots
    for (int i = 0; i < n; ++i) {
      const Vec3d &pos = constellationPositions_[i];
      if (pos.normSquared() < 0.01)
        continue;
      Vec3d sp;
      if (!prj->projectCheck(pos, sp))
        continue;
      float sx = static_cast<float>(sp[0]);
      float sy = static_cast<float>(sp[1]);

      // Color by setup role
      if (i == setupStartIdx_) {
        painter.setColor(kColCurrent[0], kColCurrent[1], kColCurrent[2], 1.0f);
        painter.drawCircle(sx, sy, kCurrentRadius);
        setPainterFont(painter, fontLargeS, dpr);
        painter.drawText(sx + kCurrentRadius + 4 * dpr, sy + 4 * dpr, "START");
      } else if (i == setupTargetIdx_ && setupUseTarget_) {
        painter.setColor(kColTarget[0], kColTarget[1], kColTarget[2], 0.9f);
        painter.drawCircle(sx, sy, kTargetRadius);
        setPainterFont(painter, fontSmallS, dpr);
        QString targetName = QString::fromStdString(graph_->vertex_names_[i]);
        painter.drawText(sx + kTargetRadius + 4 * dpr, sy + 4 * dpr,
                         targetName);
      } else if (i < static_cast<int>(setupBlocked_.size()) &&
                 setupBlocked_[i]) {
        painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2], 0.7f);
        painter.drawCircle(sx, sy, kReachableRadius);
        setPainterFont(painter, fontSmallS, dpr);
        painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2], 0.6f);
        painter.drawText(sx + kReachableRadius + 4 * dpr, sy + 4 * dpr, "X");
      } else {
        painter.setColor(kColSetup[0], kColSetup[1], kColSetup[2], 0.3f);
        painter.drawCircle(sx, sy, kDisconnRadius);
        setPainterFont(painter, fontSmallS, dpr);
        painter.setColor(kColSetup[0], kColSetup[1], kColSetup[2], 0.45f);
        QString abbr = QString::fromStdString(graph_->vertex_names_[i]);
        painter.drawText(sx + kDisconnRadius + 3 * dpr, sy + 4 * dpr, abbr);
      }
    }
    return;
  }

  if (!gameModel_ || phase_ == Phase::Idle)
    return;

  const int current = gameModel_->currentConstellation();
  const std::optional<int> target = gameModel_->targetConstellation();

  std::vector<VertexState> vstate = classifyVertices();
  std::vector<uvg::MoveEvaluation> sortedEvals = sortedEvaluations();

  std::map<int, const uvg::MoveEvaluation *> evalMap;
  for (const auto &ev : sortedEvals)
    evalMap[ev.move_] = &ev;

  // ---- 1. Background graph edges (all alive vertices) ----
  {
    painter.setLineWidth(0.5f * dpr);
    painter.setLineSmooth(true);
    const auto &adj = graph_->adjacency_list_;
    for (size_t u = 0; u < adj.size(); ++u) {
      for (int v : adj[u]) {
        if (v <= static_cast<int>(u))
          continue;
        bool uDead = (vstate[u] == VertexState::Visited ||
                      vstate[u] == VertexState::Blocked);
        bool vDead = (static_cast<size_t>(v) >= vstate.size() ||
                      vstate[v] == VertexState::Visited ||
                      vstate[v] == VertexState::Blocked);
        if (uDead || vDead)
          continue;
        const Vec3d &fp = constellationPositions_[u];
        const Vec3d &tp = constellationPositions_[v];
        if (fp.normSquared() < 0.01 || tp.normSquared() < 0.01)
          continue;
        // Brighter for edges touching reachable/legal/current, dimmer for
        // disconnected-only. Kept subtle overall — this is background
        // context, not the focus of the view.
        bool uActive = (vstate[u] != VertexState::Disconnected);
        bool vActive = (vstate[v] != VertexState::Disconnected);
        float a = (uActive && vActive) ? 0.16f : 0.07f;
        painter.setColor(kColEdgeBg[0], kColEdgeBg[1], kColEdgeBg[2], a);
        drawEdge(painter, fp, tp);
      }
    }
  }

  // ---- 2. Played path on sky ----
  drawPath(core, painter, prj);

  // ---- 3. Edges from current to legal moves ----
  {
    painter.setLineWidth(2.0f * dpr);
    painter.setLineSmooth(true);
    for (int i = 0; i < n; ++i) {
      if (vstate[i] != VertexState::LegalWin &&
          vstate[i] != VertexState::LegalLoss &&
          vstate[i] != VertexState::LegalUnknown)
        continue;

      const Vec3d &from = constellationPositions_[current];
      const Vec3d &to = constellationPositions_[i];
      if (from.normSquared() < 0.01 || to.normSquared() < 0.01)
        continue;

      if (vstate[i] == VertexState::LegalWin)
        painter.setColor(kColWin[0], kColWin[1], kColWin[2],
                         0.55f + 0.2f * pulse);
      else if (vstate[i] == VertexState::LegalLoss)
        painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2],
                         0.42f + 0.14f * pulse);
      else
        painter.setColor(kColUnknown[0], kColUnknown[1], kColUnknown[2],
                         0.48f + 0.14f * pulse);
      drawEdge(painter, from, to);
    }
  }

  // ---- 4. Draw all constellation markers ----
  for (int i = 0; i < n; ++i) {
    if (i >= static_cast<int>(constellationPositions_.size()))
      break;
    const Vec3d &pos = constellationPositions_[i];
    if (pos.normSquared() < 0.01)
      continue;

    Vec3d sp;
    if (!prj->projectCheck(pos, sp))
      continue;

    float sx = static_cast<float>(sp[0]);
    float sy = static_cast<float>(sp[1]);
    float radius;
    float alpha;
    const float *col;
    int visitedMoveNum = -1; // only set for VertexState::Visited

    switch (vstate[i]) {
    case VertexState::Current:
      col = kColCurrent;
      radius = kCurrentRadius;
      alpha = 1.0f;
      break;
    case VertexState::LegalWin:
      col = kColWin;
      radius = kLegalMoveRadius + 2.f * dpr * pulse;
      alpha = 0.7f + 0.25f * pulse;
      break;
    case VertexState::LegalLoss:
      col = kColLoss;
      radius = kLegalMoveRadius + 1.f * dpr * pulse;
      alpha = 0.6f + 0.2f * pulse;
      break;
    case VertexState::LegalUnknown:
      col = kColUnknown;
      radius = kLegalMoveRadius + 1.5f * dpr * pulse;
      alpha = 0.65f + 0.2f * pulse;
      break;
    case VertexState::Reachable:
      col = kColReachable;
      radius = kReachableRadius;
      alpha = 0.65f;
      break;
    case VertexState::Visited: {
      // Color by which player made the move that reached this vertex, so
      // the sky trail always shows who went where.
      int mover = 0;
      for (int m = 0; m < static_cast<int>(moveHistory_.size()); ++m) {
        if (moveHistory_[m] == i) {
          visitedMoveNum = m + 1;
          mover = moverForHistoryIndex(m);
          break;
        }
      }
      col = playerMoveColor(mover);
      radius = kDisconnRadius + 1.f * dpr;
      alpha = 0.62f;
      break;
    }
    case VertexState::Blocked:
      col = kColBlocked;
      radius = kDisconnRadius + 2.f * dpr;
      alpha = 0.82f;
      break;
    case VertexState::Disconnected:
    default:
      col = kColDisconn;
      radius = kDisconnRadius;
      alpha = 0.45f;
      break;
    }

    painter.setColor(col[0], col[1], col[2], alpha);
    painter.drawCircle(sx, sy, radius);

    if (vstate[i] == VertexState::Current) {
      painter.setColor(col[0], col[1], col[2], 0.4f);
      painter.drawSprite2dMode(sx, sy, radius * 0.6f);
    }

    // Labels (screen-space, boosted brightness + outline for readability)
    QString abbr = QString::fromStdString(graph_->vertex_names_[i]);
    float labelX = sx + radius + kVertexLabelOffsetX;
    float labelY = sy + kVertexLabelOffsetY;

    if (vstate[i] == VertexState::Current) {
      drawOutlinedVertexLabel(painter, labelX + 2.f * dpr, labelY + 3.f * dpr,
                              abbr, fontVertexLabelCurrentS, col, 1.0f, dpr);
    } else if (vstate[i] == VertexState::LegalWin ||
               vstate[i] == VertexState::LegalLoss) {
      // classifyVertices() only assigns these two states once depth is
      // resolved exactly, so the tag here is always a final, non-"+" value.
      auto it = evalMap.find(i);
      QString tag = (it != evalMap.end())
                        ? QString("%1%2").arg(it->second->is_winning_move_
                                                  ? "W"
                                                  : "L")
                              .arg(it->second->depth_to_end_)
                        : QString();
      QString label = tag.isEmpty() ? abbr : QString("%1 %2").arg(abbr, tag);
      drawOutlinedVertexLabel(painter, labelX, labelY, label, fontVertexLabelS,
                              col, 1.0f, dpr);
    } else if (vstate[i] == VertexState::LegalUnknown) {
      // Verdict not revealed yet (depth not resolved) — just the name, no
      // win/loss tag.
      drawOutlinedVertexLabel(painter, labelX, labelY, abbr, fontVertexLabelS,
                              col, 0.9f, dpr);
    } else if (vstate[i] == VertexState::Reachable) {
      drawOutlinedVertexLabel(painter, labelX, labelY, abbr, fontVertexLabelS,
                              col, 0.9f, dpr);
    } else if (vstate[i] == VertexState::Blocked) {
      // Blocked — show name with X, brighter
      drawOutlinedVertexLabel(painter, labelX, labelY, abbr + " X",
                              fontVertexLabelS, col, 0.98f, dpr);
      // Draw cross lines through the circle
      painter.setLineWidth(1.5f * dpr);
      painter.setLineSmooth(true);
      float cr = radius * 0.7f;
      painter.drawLine2d(sx - cr, sy - cr, sx + cr, sy + cr);
      painter.drawLine2d(sx - cr, sy + cr, sx + cr, sy - cr);
    } else if (vstate[i] == VertexState::Visited) {
      // Visited — show which player moved here and in what order.
      const QString playerTag =
          visitedMoveNum > 0
              ? QString(" P%1").arg(moverForHistoryIndex(visitedMoveNum - 1))
              : QString();
      const QString visitedLabel =
          (visitedMoveNum > 0)
              ? QString("%1 #%2%3").arg(abbr).arg(visitedMoveNum).arg(playerTag)
              : abbr;
      drawOutlinedVertexLabel(painter, labelX, labelY, visitedLabel,
                              fontVertexLabelS, col, 0.88f, dpr);
    } else {
      // Disconnected — still readable, but visually lower priority
      drawOutlinedVertexLabel(painter, labelX, labelY, abbr, fontVertexLabelS,
                              col, 0.8f, dpr);
    }
  }

  // ---- 5. Target marker ----
  if (target.has_value()) {
    int t = target.value();
    if (t >= 0 && t < n) {
      Vec3d sp;
      if (prj->projectCheck(constellationPositions_[t], sp)) {
        float sx = static_cast<float>(sp[0]);
        float sy = static_cast<float>(sp[1]);
        painter.setColor(kColTarget[0], kColTarget[1], kColTarget[2],
                         0.7f + 0.3f * pulse);
        painter.drawCircle(sx, sy, kTargetRadius + 3.f * dpr * pulse);
        setPainterFont(painter, fontSmallS, dpr);
        painter.setColor(kColTarget[0], kColTarget[1], kColTarget[2], 0.95f);
        QString targetName = QString::fromStdString(graph_->vertex_names_[t]);
        painter.drawText(sx + kTargetRadius + 6 * dpr, sy + 4 * dpr,
                         targetName);
      }
    }
  }
}

// ---- Draw played path on sky -------------------------------------------

void ConstellationGameModule::drawPath(StelCore * /*core*/,
                                       StelPainter &painter,
                                       const StelProjectorP &prj) {
  if (moveHistory_.size() < 2)
    return;

  const float dpr = static_cast<float>(prj->getDevicePixelsPerPixel());
  const float kPathDotRadius = ::kPathDotRadius * dpr;
  const QFont fontSmallS = scaleFont(fontSmall_, dpr);

  // Draw arcs between consecutive path entries, colored by whoever made
  // that move — this is what lets you see at a glance who went where.
  painter.setLineWidth(3.0f * dpr);
  painter.setLineSmooth(true);

  for (size_t i = 0; i + 1 < moveHistory_.size(); ++i) {
    int a = moveHistory_[i];
    int b = moveHistory_[i + 1];
    if (a < 0 || a >= static_cast<int>(constellationPositions_.size()))
      continue;
    if (b < 0 || b >= static_cast<int>(constellationPositions_.size()))
      continue;
    const Vec3d &fp = constellationPositions_[a];
    const Vec3d &tp = constellationPositions_[b];
    if (fp.normSquared() < 0.01 || tp.normSquared() < 0.01)
      continue;

    // Fade older segments
    float age = static_cast<float>(moveHistory_.size() - 1 - i) /
                static_cast<float>(moveHistory_.size());
    float alpha = 0.85f - 0.4f * age;
    const float *col = playerMoveColor(moverForHistoryIndex(
        static_cast<int>(i + 1))); // i+1 >= 1: always an actual move
    painter.setColor(col[0], col[1], col[2], alpha);
    drawEdge(painter, fp, tp);
  }

  // Draw small dots at each path waypoint (except current, which has its own
  // marker), also colored per mover.
  for (size_t i = 0; i + 1 < moveHistory_.size(); ++i) {
    int idx = moveHistory_[i];
    if (idx < 0 || idx >= static_cast<int>(constellationPositions_.size()))
      continue;
    Vec3d sp;
    if (!prj->projectCheck(constellationPositions_[idx], sp))
      continue;
    float sx = static_cast<float>(sp[0]);
    float sy = static_cast<float>(sp[1]);
    float age = static_cast<float>(moveHistory_.size() - 1 - i) /
                static_cast<float>(moveHistory_.size());
    const float *col =
        playerMoveColor(moverForHistoryIndex(static_cast<int>(i)));
    painter.setColor(col[0], col[1], col[2], 0.75f - 0.35f * age);
    painter.drawCircle(sx, sy, kPathDotRadius);

    // Turn number near the dot (inherits the dot's color/alpha).
    setPainterFont(painter, fontSmallS, dpr);
    painter.drawText(sx + kPathDotRadius + 2 * dpr, sy + 3 * dpr,
                     QString::number(i + 1));
  }
}

// ---- HUD ---------------------------------------------------------------

void ConstellationGameModule::drawHUD(StelCore *core) {
  StelPainter painter(core->getProjection2d());
  painter.setBlending(true);

  const StelProjectorP prj = painter.getProjector();
  const float dpr = static_cast<float>(prj->getDevicePixelsPerPixel());
  const int vpW = prj->getViewportWidth();
  const int vpH = prj->getViewportHeight();
  // Narrower than the old 480 — the HUD font is half the size it used to
  // be, so the old width left a wide dead strip of unused panel to its
  // right, making the panel read as too far left/off-center.
  const int hudW = static_cast<int>(std::lround(380 * dpr));
  const int hudX = vpW - hudW;
  int y = vpH - static_cast<int>(std::lround(30 * dpr));

  // HUD text is deliberately smaller than the design pixel size —
  // it's a lot of text in a small corner of the screen.
  const QFont fontLargeS = scaleFont(fontLarge_, dpr * 0.75f);
  const QFont fontSmallS = scaleFont(fontSmall_, dpr * 0.75f);
  QFontMetrics metrics(fontSmallS);
  // Line pitch tracks the active font's real metrics (ascent+descent+leading)
  // plus fixed padding, instead of a font-size-independent pixel constant —
  // font rendering/hinting differs enough across platforms (e.g. macOS vs
  // Linux) that a fixed value overlaps lines on some systems.
  int kHudLineH = metrics.height() + static_cast<int>(std::lround(8 * dpr));

  // Opaque-ish backing panel so sky content (constellation labels, stars)
  // behind the HUD doesn't bleed through and make the text unreadable.
  painter.setColor(0.02f, 0.03f, 0.07f, 0.6f);
  painter.drawRect2d(static_cast<float>(hudX) - 14.f * dpr, 0.f,
                     static_cast<float>(hudW) + 14.f * dpr,
                     static_cast<float>(vpH), false);
  auto setHudFont = [&](const QFont &font) {
    setPainterFont(painter, font, dpr);
    metrics = QFontMetrics(font);
    kHudLineH = metrics.height() + static_cast<int>(std::lround(8 * dpr));
  };
  auto drawClampedText = [&](int x, int y, const QString &text,
                             int maxWidth = -1) {
    if (maxWidth < 0)
      maxWidth = hudW - static_cast<int>(std::lround(16 * dpr));
    QString t = text;
    if (metrics.horizontalAdvance(t) > maxWidth) {
      t = metrics.elidedText(t, Qt::ElideRight, maxWidth);
    }
    painter.drawText(x, y, t);
  };

  // ---- Title ----
  setHudFont(fontLargeS);
  painter.setColor(0.6f, 0.85f, 1.0f, 1.0f);
  drawClampedText(hudX, y, "CONSTELLATION GAME");
  y -= kHudLineH - static_cast<int>(std::lround(6 * dpr));
  setHudFont(fontSmallS);

  // ---- Keyboard text entry (player names / typed moves) ----
  if (textEntryMode_ != TextEntryMode::None) {
    QString prompt;
    switch (textEntryMode_) {
    case TextEntryMode::Player1Name:
      prompt = "Enter Player 1 name:";
      break;
    case TextEntryMode::Player2Name:
      prompt = "Enter Player 2 name:";
      break;
    case TextEntryMode::ManualMove:
      prompt = QString("Type %1's move (constellation):")
                   .arg(playerDisplayName(currentPlayer_));
      break;
    case TextEntryMode::None:
      break;
    }
    painter.setColor(kColSetup[0], kColSetup[1], kColSetup[2], 1.0f);
    drawClampedText(hudX, y, prompt);
    y -= kHudLineH;

    const bool showCursor = std::fmod(hoverPulse_, 2.f * static_cast<float>(M_PI)) <
                            static_cast<float>(M_PI);
    QString shown = textEntryBuffer_ + (showCursor ? "_" : " ");
    painter.setColor(1.0f, 1.0f, 1.0f, 1.0f);
    drawClampedText(hudX + static_cast<int>(std::lround(8 * dpr)), y, shown);
    y -= kHudLineH;

    if (!textEntryError_.isEmpty()) {
      painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2], 1.0f);
      drawClampedText(hudX + static_cast<int>(std::lround(8 * dpr)), y,
                      textEntryError_);
      y -= kHudLineH;
    }

    painter.setColor(0.6f, 0.6f, 0.6f, 0.75f);
    drawClampedText(hudX, y, "Enter = confirm | Esc = cancel");
    y -= kHudLineH + static_cast<int>(std::lround(4 * dpr));
  }

  // ---- Setup mode HUD ----
  if (setupStep_ != SetupStep::None) {
    painter.setColor(kColSetup[0], kColSetup[1], kColSetup[2], 1.0f);
    drawClampedText(hudX, y, "=== GAME SETUP ===");
    y -= kHudLineH;

    painter.setColor(0.8f, 0.8f, 0.8f, 0.9f);
    if (setupStep_ == SetupStep::PickStart) {
      drawClampedText(hudX, y, "Click a constellation for START.");
      if (!useFinalVertex_) {
        y -= kHudLineH;
        painter.setColor(0.6f, 0.6f, 0.6f, 0.7f);
        drawClampedText(hudX, y, "(no target — F to toggle)");
      }
    } else if (setupStep_ == SetupStep::PickTarget) {
      drawClampedText(hudX, y,
                      QString("Start: %1")
                          .arg(QString::fromStdString(
                              graph_->vertex_names_[setupStartIdx_])));
      y -= kHudLineH;
      drawClampedText(hudX, y, "Click a constellation for TARGET.");
      y -= kHudLineH;
      painter.setColor(0.6f, 0.6f, 0.6f, 0.7f);
      drawClampedText(hudX, y, "Enter = skip (no target)");
    } else if (setupStep_ == SetupStep::PickBlocked) {
      drawClampedText(hudX, y,
                      QString("Start: %1")
                          .arg(QString::fromStdString(
                              graph_->vertex_names_[setupStartIdx_])));
      y -= kHudLineH;
      if (setupUseTarget_)
        drawClampedText(hudX, y,
                        QString("Target: %1")
                            .arg(QString::fromStdString(
                                graph_->vertex_names_[setupTargetIdx_])));
      else
        drawClampedText(hudX, y, "Target: none");
      y -= kHudLineH;
      int blocked = 0;
      for (auto b : setupBlocked_)
        if (b)
          blocked++;
      drawClampedText(hudX, y,
                      QString("Blocked: %1 — click to toggle").arg(blocked));
      y -= kHudLineH;
      painter.setColor(0.78f, 0.8f, 0.86f, 0.9f);
      drawClampedText(hudX, y, "Enter = start game | Esc = cancel");
    }
    return;
  }

  if (phase_ == Phase::Idle) {
    painter.setColor(0.78f, 0.8f, 0.88f, 0.92f);
    drawClampedText(hudX, y, "No game in progress.");
    y -= kHudLineH;
    drawClampedText(hudX, y,
                    QString("Graph: %1-adjacency  |  Target: %2")
                        .arg(useLineGraph_ ? "Line" : "Point")
                        .arg(useFinalVertex_ ? "ON" : "OFF"));
    y -= kHudLineH;
    painter.setColor(0.6f, 0.6f, 0.6f, 0.75f);
    drawClampedText(hudX, y, "See controls, bottom-left.");
    return;
  }

  // ---- Player / turn / position ----
  {
    const float *turnCol =
        (currentPlayer_ == 1) ? kColPlayer1 : kColPlayer2;
    painter.setColor(turnCol[0], turnCol[1], turnCol[2], 1.0f);
  }

  if (phase_ == Phase::Playing)
    drawClampedText(hudX, y,
                    QString("%1's turn").arg(playerDisplayName(currentPlayer_)));
  y -= kHudLineH;

  if (gameModel_) {
    painter.setColor(kColCurrent[0], kColCurrent[1], kColCurrent[2], 0.9f);
    drawClampedText(hudX, y,
                    QString("At: %1   Turn: %2")
                        .arg(gameModel_->getConstellationName(
                            gameModel_->currentConstellation()))
                        .arg(gameModel_->getTurnNumber()));
    y -= kHudLineH;

    // Target
    auto target = gameModel_->targetConstellation();
    if (target.has_value()) {
      painter.setColor(kColTarget[0], kColTarget[1], kColTarget[2], 0.9f);
      drawClampedText(
          hudX, y,
          QString("Target: %1")
              .arg(gameModel_->getConstellationName(target.value())));
      y -= kHudLineH;
    }
  }

  // ---- Solver params (state only — controls live bottom-left) ----
  {
    y -= static_cast<int>(std::lround(2 * dpr));
    painter.setColor(0.76f, 0.78f, 0.9f, 0.9f);
    drawClampedText(hudX, y,
                    QString("Graph: %1-adjacency | Solver nodes: %2")
                        .arg(useLineGraph_ ? "Line" : "Point")
                        .arg(solverNodeLimit_));
    y -= kHudLineH;
    if (analysisValid_) {
      drawClampedText(hudX, y,
                      QString("Completed depth: %1")
                          .arg(currentAnalysis_.completed_depth_));
      y -= kHudLineH;
    }
  }

  // ---- Move list ----
  // No overall "WINNING/LOSING position" verdict here by design — same
  // reasoning as the per-move tags below: don't announce a conclusion
  // before the player has had a chance to work it out from the moves.
  if (analysisValid_ && phase_ == Phase::Playing) {
    y -= static_cast<int>(std::lround(10 * dpr));

    // Sorted move list
    painter.setColor(0.82f, 0.84f, 0.94f, 0.92f);
    drawClampedText(hudX, y, "Moves (best first):");
    y -= kHudLineH;

    auto sorted = sortedEvaluations();
    const int indent = static_cast<int>(std::lround(8 * dpr));
    for (const auto &ev : sorted) {
      QString name = gameModel_->getConstellationName(ev.move_);
      QString tag;
      // The WIN/LOSS verdict itself is decided by an exact polynomial-time
      // matching algorithm and is never a guess — but the node-budget-
      // limited search only sometimes resolves the *exact* distance to the
      // end. Revealing "LOSS in 10+" reads as more certain/alarming than
      // "we haven't finished counting yet" actually is, so keep the tag
      // neutral until depth_to_end_ is exactly resolved.
      if (ev.depth_to_end_ > 0 && ev.is_depth_exact_) {
        if (ev.is_winning_move_) {
          painter.setColor(kColWin[0], kColWin[1], kColWin[2], 0.9f);
          tag = QString("WIN in %1").arg(ev.depth_to_end_);
        } else {
          painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2], 0.9f);
          tag = QString("LOSS in %1").arg(ev.depth_to_end_);
        }
      } else {
        painter.setColor(kColUnknown[0], kColUnknown[1], kColUnknown[2],
                         0.75f);
        tag = "...";
      }
      drawClampedText(hudX + indent, y,
                      QString("%1  %2").arg(name, -4).arg(tag));
      y -= kHudLineH;
    }
  }

  // ---- Played path (text), colored per player ----
  if (!moveHistory_.empty() && gameModel_) {
    y -= static_cast<int>(std::lround(6 * dpr));
    painter.setColor(kColPath[0], kColPath[1], kColPath[2], 0.8f);
    drawClampedText(hudX, y, "Path:");
    y -= kHudLineH;

    struct PathToken {
      QString text;
      const float *col;
    };
    std::vector<PathToken> tokens;
    const QString arrowSep = QString::fromUtf8(" → ");
    for (size_t i = 0; i < moveHistory_.size(); ++i) {
      if (i > 0)
        tokens.push_back({arrowSep, kColPath});
      const float *col =
          playerMoveColor(moverForHistoryIndex(static_cast<int>(i)));
      tokens.push_back({QString("%1.%2").arg(i + 1).arg(
                            gameModel_->getConstellationName(moveHistory_[i])),
                        col});
    }

    const int pathMaxWidth =
        hudW - static_cast<int>(std::lround(24 * dpr)); // left+right margin
    const int textX = hudX + static_cast<int>(std::lround(8 * dpr));
    size_t ti = 0;
    while (ti < tokens.size()) {
      size_t lineEnd = ti;
      QString probe;
      while (lineEnd < tokens.size()) {
        QString candidate = probe + tokens[lineEnd].text;
        if (!probe.isEmpty() &&
            metrics.horizontalAdvance(candidate) > pathMaxWidth)
          break;
        probe = candidate;
        ++lineEnd;
      }
      if (lineEnd == ti) // a single token wider than the line — draw it anyway
        ++lineEnd;

      float x = static_cast<float>(textX);
      for (size_t k = ti; k < lineEnd; ++k) {
        painter.setColor(tokens[k].col[0], tokens[k].col[1], tokens[k].col[2],
                         0.85f);
        painter.drawText(x, static_cast<float>(y), tokens[k].text);
        x += metrics.horizontalAdvance(tokens[k].text);
      }
      y -= kHudLineH;
      ti = lineEnd;
    }
  }

  // ---- Game over ----
  if (phase_ == Phase::GameOver && !statusMessage_.isEmpty()) {
    y -= static_cast<int>(std::lround(8 * dpr));
    painter.setColor(kColTarget[0], kColTarget[1], kColTarget[2], 1.0f);
    setHudFont(fontLargeS);
    painter.drawText(hudX, y, statusMessage_);
  }
}

// ---- Controls legend (bottom-left) --------------------------------------

void ConstellationGameModule::drawControlsLegend(StelCore *core) {
  StelPainter painter(core->getProjection2d());
  painter.setBlending(true);
  const StelProjectorP prj = painter.getProjector();
  const float dpr = static_cast<float>(prj->getDevicePixelsPerPixel());

  // Reference legend, not primary game state — kept small so it stays out
  // of the way, but still legible.
  QFont legendFont = fontSmall_;
  legendFont.setPixelSize(
      std::max(1, static_cast<int>(std::lround(14 * dpr / 1.8f))));
  QFontMetrics metrics(legendFont);
  setPainterFont(painter, legendFont, dpr);

  static const char *const kLines[] = {
      "CONTROLS",
      "Alt+G  show/hide overlay",
      "Alt+Shift+R  random game   |   Alt+Shift+C  custom setup",
      "Alt+Shift+L  toggle graph   |   Alt+F  toggle target",
      "Alt+Shift+N  player names   |   Alt+Shift+M  type a move",
      "Click  move   |   X  best move   |   Y  random move",
      "U / Shift+U  solver nodes ×2 / ÷2   |   Alt+Z  undo",
  };
  const int lineCount = static_cast<int>(sizeof(kLines) / sizeof(kLines[0]));
  const int lineH =
      metrics.height() + static_cast<int>(std::lround(5 * dpr));
  const int marginX = static_cast<int>(std::lround(16 * dpr));
  const int marginY = static_cast<int>(std::lround(14 * dpr));

  int maxTextW = 0;
  for (const char *line : kLines)
    maxTextW =
        std::max(maxTextW, metrics.horizontalAdvance(QString::fromUtf8(line)));

  const int panelW = maxTextW + 2 * marginX;
  const int panelH = lineH * lineCount + 2 * marginY -
                     static_cast<int>(std::lround(5 * dpr));

  painter.setColor(0.02f, 0.03f, 0.07f, 0.55f);
  painter.drawRect2d(0.f, 0.f, static_cast<float>(panelW),
                     static_cast<float>(panelH), false);

  int y = marginY + lineH * (lineCount - 1);
  painter.setColor(0.65f, 0.85f, 1.0f, 0.95f);
  painter.drawText(marginX, y, QString::fromUtf8(kLines[0]));
  y -= lineH;

  painter.setColor(0.75f, 0.78f, 0.85f, 0.85f);
  for (int i = 1; i < lineCount; ++i) {
    painter.drawText(marginX, y, QString::fromUtf8(kLines[i]));
    y -= lineH;
  }
}

void ConstellationGameModule::drawEdge(StelPainter &painter, const Vec3d &from,
                                       const Vec3d &to) {
  Vec3d f = from, t = to;
  painter.drawGreatCircleArc(f, t);
}

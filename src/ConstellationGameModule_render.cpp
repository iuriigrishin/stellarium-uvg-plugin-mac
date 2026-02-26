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

// ---- Rendering constants ------------------------------------------------
namespace {
// Marker radii in screen pixels
constexpr float kCurrentRadius = 24.f;
constexpr float kLegalMoveRadius = 16.f;
constexpr float kReachableRadius = 8.f;
constexpr float kDisconnRadius = 6.f;
constexpr float kTargetRadius = 22.f;
constexpr float kPathDotRadius = 5.f;
// HUD
constexpr int kHudLineH = 20;

// Colors (r, g, b)
constexpr float kColCurrent[] = {0.95f, 1.0f, 1.0f};
constexpr float kColWin[] = {0.25f, 1.0f, 0.45f};
constexpr float kColLoss[] = {1.0f, 0.35f, 0.3f};
constexpr float kColUnknown[] = {1.0f, 0.9f, 0.15f};
constexpr float kColReachable[] = {0.55f, 0.72f, 1.0f};
constexpr float kColVisited[] = {0.8f, 0.58f,
                                 1.0f}; // brighter path/visited color
constexpr float kColBlocked[] = {1.0f, 0.38f,
                                 0.28f}; // brighter red for blocked
constexpr float kColDisconn[] = {0.58f, 0.6f, 0.68f};
constexpr float kColTarget[] = {1.0f, 0.85f, 0.0f};
constexpr float kColEdgeBg[] = {0.36f, 0.46f, 0.78f};
constexpr float kColPath[] = {0.86f, 0.68f,
                              1.0f}; // played path — bright purple
constexpr float kColSetup[] = {1.0f, 1.0f,
                               0.3f}; // setup highlight — bright yellow

// Vertex label readability tuning
constexpr float kVertexLabelScale = 1.7f;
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
                                    const float *baseColor, float alpha) {
  if (text.isEmpty())
    return;

  painter.setFont(font);
  const RgbColor c = boostVertexLabelColor(baseColor);
  const float a = clamp01(alpha);
  const float outlineA = clamp01(std::max(0.72f, a * 0.9f));
  const float shadowA = clamp01(std::max(0.78f, a * 0.95f));
  const float o = static_cast<float>(kVertexLabelOutlinePx);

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
}

void ConstellationGameModule::drawSkyOverlay(StelCore *core) {
  if (!graph_)
    return;

  const StelProjectorP prj = core->getProjection(StelCore::FrameJ2000);
  StelPainter painter(prj);
  painter.setBlending(true);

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
        painter.setFont(fontLarge_);
        painter.drawText(sx + kCurrentRadius + 4, sy + 4, "START");
      } else if (i == setupTargetIdx_ && setupUseTarget_) {
        painter.setColor(kColTarget[0], kColTarget[1], kColTarget[2], 0.9f);
        painter.drawCircle(sx, sy, kTargetRadius);
        painter.setFont(fontSmall_);
        QString targetName = QString::fromStdString(graph_->vertex_names_[i]);
        painter.drawText(sx + kTargetRadius + 4, sy + 4, targetName);
      } else if (i < static_cast<int>(setupBlocked_.size()) &&
                 setupBlocked_[i]) {
        painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2], 0.7f);
        painter.drawCircle(sx, sy, kReachableRadius);
        painter.setFont(fontSmall_);
        painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2], 0.6f);
        painter.drawText(sx + kReachableRadius + 4, sy + 4, "X");
      } else {
        painter.setColor(kColSetup[0], kColSetup[1], kColSetup[2], 0.3f);
        painter.drawCircle(sx, sy, kDisconnRadius);
        painter.setFont(fontSmall_);
        painter.setColor(kColSetup[0], kColSetup[1], kColSetup[2], 0.45f);
        QString abbr = QString::fromStdString(graph_->vertex_names_[i]);
        painter.drawText(sx + kDisconnRadius + 3, sy + 4, abbr);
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
    painter.setLineWidth(0.8f);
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
        // disconnected-only
        bool uActive = (vstate[u] != VertexState::Disconnected);
        bool vActive = (vstate[v] != VertexState::Disconnected);
        float a = (uActive && vActive) ? 0.38f : 0.18f;
        painter.setColor(kColEdgeBg[0], kColEdgeBg[1], kColEdgeBg[2], a);
        drawEdge(painter, fp, tp);
      }
    }
  }

  // ---- 2. Played path on sky ----
  drawPath(core, painter, prj);

  // ---- 3. Edges from current to legal moves ----
  {
    painter.setLineWidth(2.0f);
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

    switch (vstate[i]) {
    case VertexState::Current:
      col = kColCurrent;
      radius = kCurrentRadius;
      alpha = 1.0f;
      break;
    case VertexState::LegalWin:
      col = kColWin;
      radius = kLegalMoveRadius + 2.f * pulse;
      alpha = 0.7f + 0.25f * pulse;
      break;
    case VertexState::LegalLoss:
      col = kColLoss;
      radius = kLegalMoveRadius + 1.f * pulse;
      alpha = 0.6f + 0.2f * pulse;
      break;
    case VertexState::LegalUnknown:
      col = kColUnknown;
      radius = kLegalMoveRadius + 1.5f * pulse;
      alpha = 0.65f + 0.2f * pulse;
      break;
    case VertexState::Reachable:
      col = kColReachable;
      radius = kReachableRadius;
      alpha = 0.65f;
      break;
    case VertexState::Visited:
      col = kColVisited;
      radius = kDisconnRadius + 1.f;
      alpha = 0.62f;
      break;
    case VertexState::Blocked:
      col = kColBlocked;
      radius = kDisconnRadius + 2.f;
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
      drawOutlinedVertexLabel(painter, labelX + 2.f, labelY + 3.f, abbr,
                              fontVertexLabelCurrent_, col, 1.0f);
    } else if (vstate[i] == VertexState::LegalWin ||
               vstate[i] == VertexState::LegalLoss ||
               vstate[i] == VertexState::LegalUnknown) {
      QString tag;
      auto it = evalMap.find(i);
      if (it != evalMap.end()) {
        const auto &ev = *(it->second);
        tag = ev.is_winning_move_ ? "W" : "L";
        if (ev.depth_to_end_ > 0) {
          tag += QString::number(ev.depth_to_end_);
          if (!ev.is_depth_exact_)
            tag += "+";
        }
      }
      QString label = tag.isEmpty() ? abbr : QString("%1 %2").arg(abbr, tag);
      drawOutlinedVertexLabel(painter, labelX, labelY, label, fontVertexLabel_,
                              col, 1.0f);
    } else if (vstate[i] == VertexState::Reachable) {
      drawOutlinedVertexLabel(painter, labelX, labelY, abbr, fontVertexLabel_,
                              col, 0.9f);
    } else if (vstate[i] == VertexState::Blocked) {
      // Blocked — show name with X, brighter
      drawOutlinedVertexLabel(painter, labelX, labelY, abbr + " X",
                              fontVertexLabel_, col, 0.98f);
      // Draw cross lines through the circle
      painter.setLineWidth(1.5f);
      painter.setLineSmooth(true);
      float cr = radius * 0.7f;
      painter.drawLine2d(sx - cr, sy - cr, sx + cr, sy + cr);
      painter.drawLine2d(sx - cr, sy + cr, sx + cr, sy - cr);
    } else if (vstate[i] == VertexState::Visited) {
      // Visited — show name with move number
      int moveNum = -1;
      for (int m = 0; m < static_cast<int>(moveHistory_.size()); ++m) {
        if (moveHistory_[m] == i) {
          moveNum = m + 1;
          break;
        }
      }
      const QString visitedLabel =
          (moveNum > 0) ? QString("%1 #%2").arg(abbr).arg(moveNum) : abbr;
      drawOutlinedVertexLabel(painter, labelX, labelY, visitedLabel,
                              fontVertexLabel_, col, 0.88f);
    } else {
      // Disconnected — still readable, but visually lower priority
      drawOutlinedVertexLabel(painter, labelX, labelY, abbr, fontVertexLabel_,
                              col, 0.8f);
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
        painter.drawCircle(sx, sy, kTargetRadius + 3.f * pulse);
        painter.setFont(fontSmall_);
        painter.setColor(kColTarget[0], kColTarget[1], kColTarget[2], 0.95f);
        QString targetName = QString::fromStdString(graph_->vertex_names_[t]);
        painter.drawText(sx + kTargetRadius + 6, sy + 4, targetName);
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

  // Draw arcs between consecutive path entries
  painter.setLineWidth(3.0f);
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
    painter.setColor(kColPath[0], kColPath[1], kColPath[2], alpha);
    drawEdge(painter, fp, tp);
  }

  // Draw small dots at each path waypoint (except current, which has its own
  // marker)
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
    painter.setColor(kColPath[0], kColPath[1], kColPath[2],
                     0.75f - 0.35f * age);
    painter.drawCircle(sx, sy, kPathDotRadius);

    // Turn number near the dot
    painter.setFont(fontSmall_);
    painter.drawText(sx + kPathDotRadius + 2, sy + 3, QString::number(i + 1));
  }
}

// ---- HUD ---------------------------------------------------------------

void ConstellationGameModule::drawHUD(StelCore *core) {
  StelPainter painter(core->getProjection2d());
  painter.setBlending(true);

  const int vpW = painter.getProjector()->getViewportWidth();
  const int hudW = 480;
  const int hudX = vpW - hudW;
  int y = painter.getProjector()->getViewportHeight() - 30;
  QFontMetrics metrics(fontSmall_);
  auto setHudFont = [&](const QFont &font) {
    painter.setFont(font);
    metrics = QFontMetrics(font);
  };
  auto drawClampedText = [&](int x, int y, const QString &text,
                             int maxWidth = -1) {
    if (maxWidth < 0)
      maxWidth = hudW - 16;
    QString t = text;
    if (metrics.horizontalAdvance(t) > maxWidth) {
      t = metrics.elidedText(t, Qt::ElideRight, maxWidth);
    }
    painter.drawText(x, y, t);
  };

  // ---- Title ----
  setHudFont(fontLarge_);
  painter.setColor(0.6f, 0.85f, 1.0f, 1.0f);
  drawClampedText(hudX, y, "CONSTELLATION GAME");
  y -= kHudLineH - 6;
  setHudFont(fontSmall_);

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
    drawClampedText(hudX, y, "Alt+Shift+R  Random game");
    y -= kHudLineH;
    drawClampedText(hudX, y, "Alt+Shift+C  Custom game setup");
    y -= kHudLineH;
    drawClampedText(hudX, y,
                    QString("Alt+F  Toggle target: %1")
                        .arg(useFinalVertex_ ? "ON" : "OFF"));
    y -= kHudLineH;
    drawClampedText(hudX, y,
                    QString("Graph: %1-adjacency  (Alt+Shift+L toggle)")
                        .arg(useLineGraph_ ? "Line" : "Point"));
    return;
  }

  // ---- Player / turn / position ----
  if (currentPlayer_ == 1)
    painter.setColor(0.3f, 0.8f, 1.0f, 1.0f);
  else
    painter.setColor(1.0f, 0.6f, 0.2f, 1.0f);

  if (phase_ == Phase::Playing)
    drawClampedText(hudX, y, QString("Player %1's turn").arg(currentPlayer_));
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

  // ---- Solver params ----
  {
    y -= 2;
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
    painter.setColor(0.76f, 0.78f, 0.9f, 0.82f);
    drawClampedText(hudX, y, "Alt+Z undo | X best | Y random");
    y -= kHudLineH;
    drawClampedText(hudX, y, "U double nodes | Shift+U halve");
    y -= kHudLineH;
    drawClampedText(hudX, y,
                    QString("Alt+F target: %1 | Alt+Shift+L graph")
                        .arg(useFinalVertex_ ? "ON" : "OFF"));
    y -= kHudLineH;
  }

  // ---- Position evaluation ----
  if (analysisValid_ && phase_ == Phase::Playing) {
    y -= 4;
    if (currentAnalysis_.is_winning_position_) {
      painter.setColor(kColWin[0], kColWin[1], kColWin[2], 1.0f);
      drawClampedText(hudX, y, "WINNING position");
    } else {
      painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2], 1.0f);
      drawClampedText(hudX, y, "LOSING position");
    }
    y -= kHudLineH + 2;

    // Sorted move list
    painter.setColor(0.82f, 0.84f, 0.94f, 0.92f);
    drawClampedText(hudX, y, "Moves (best first):");
    y -= kHudLineH;

    auto sorted = sortedEvaluations();
    for (const auto &ev : sorted) {
      QString name = gameModel_->getConstellationName(ev.move_);
      QString tag;
      if (ev.is_winning_move_) {
        painter.setColor(kColWin[0], kColWin[1], kColWin[2], 0.9f);
        tag = "WIN";
      } else {
        painter.setColor(kColLoss[0], kColLoss[1], kColLoss[2], 0.9f);
        tag = "LOSS";
      }
      if (ev.depth_to_end_ > 0) {
        int shownDepth = ev.depth_to_end_;
        if (!ev.is_depth_exact_) {
          shownDepth += 1;
          tag += QString(" in %1+").arg(shownDepth);
        } else {
          tag += QString(" in %1").arg(shownDepth);
        }
      }
      drawClampedText(hudX + 8, y, QString("%1  %2").arg(name, -4).arg(tag));
      y -= kHudLineH;
    }
  }

  // ---- Played path (text) ----
  if (!moveHistory_.empty() && gameModel_) {
    y -= 6;
    painter.setColor(kColPath[0], kColPath[1], kColPath[2], 0.8f);
    drawClampedText(hudX, y, "Path:");
    y -= kHudLineH;

    // Show path as: 1.Ori → 2.Tau → 3.Gem ...
    QString pathStr;
    for (size_t i = 0; i < moveHistory_.size(); ++i) {
      if (i > 0)
        pathStr += QString::fromUtf8(" → ");
      pathStr += QString("%1.%2").arg(i + 1).arg(
          gameModel_->getConstellationName(moveHistory_[i]));
    }
    // Wrap long paths over multiple lines by pixel width (avoid eliding with
    // "...")
    painter.setColor(kColPath[0], kColPath[1], kColPath[2], 0.6f);
    const int pathMaxWidth =
        hudW - 24; // account for left padding (hudX+8) and right margin
    while (!pathStr.isEmpty()) {
      QString line = pathStr;
      if (metrics.horizontalAdvance(line) > pathMaxWidth) {
        int bestCut = -1;
        int searchPos = 0;
        const QString arrowSep = QString::fromUtf8(" → ");
        while (true) {
          int arrowPos = pathStr.indexOf(arrowSep, searchPos);
          if (arrowPos < 0)
            break;
          const int candidateCut =
              arrowPos + 2; // include arrow glyph, exclude trailing space
          if (candidateCut <= 0)
            break;
          if (metrics.horizontalAdvance(pathStr.left(candidateCut).trimmed()) <=
              pathMaxWidth) {
            bestCut = candidateCut;
            searchPos = arrowPos + arrowSep.size();
            continue;
          }
          break;
        }

        if (bestCut > 0) {
          line = pathStr.left(bestCut).trimmed();
          pathStr = pathStr.mid(bestCut).trimmed();
        } else {
          // Fallback: force a hard break by widest fitting prefix.
          int cut = std::min(pathStr.length(), 1);
          while (cut < pathStr.length() &&
                 metrics.horizontalAdvance(pathStr.left(cut + 1)) <=
                     pathMaxWidth) {
            ++cut;
          }
          line = pathStr.left(cut).trimmed();
          pathStr = pathStr.mid(cut).trimmed();
        }
      } else {
        pathStr.clear();
      }
      painter.drawText(hudX + 8, y, line);
      y -= kHudLineH;
    }
  }

  // ---- Game over ----
  if (phase_ == Phase::GameOver && !statusMessage_.isEmpty()) {
    y -= 8;
    painter.setColor(kColTarget[0], kColTarget[1], kColTarget[2], 1.0f);
    setHudFont(fontLarge_);
    painter.drawText(hudX, y, statusMessage_);
    y -= kHudLineH + 4;
    setHudFont(fontSmall_);
    painter.setColor(0.6f, 0.6f, 0.6f, 0.8f);
    painter.drawText(
        hudX, y, "Alt+Z undo | Alt+Shift+C setup | Alt+Shift+R random");
  }
}

void ConstellationGameModule::drawEdge(StelPainter &painter, const Vec3d &from,
                                       const Vec3d &to) {
  Vec3d f = from, t = to;
  painter.drawGreatCircleArc(f, t);
}

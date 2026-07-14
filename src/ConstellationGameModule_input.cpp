/*
 * Constellation Game Plugin for Stellarium
 * Copyright (C) 2026 akinshchikov
 *
 * Input handling and picking logic.
 */

#include "StelApp.hpp"
#include "StelCore.hpp"
#include "StelModuleMgr.hpp"
#include "StelProjector.hpp"

#include "ConstellationGameModule.hpp"
#include "GameStateModel.hpp"

#include <QDebug>
#include <QKeyEvent>
#include <QMouseEvent>
#include <algorithm>
#include <cmath>
#include <random>

namespace {
// Click picking threshold in screen pixels.
constexpr float kPickThresholdPx = 40.f;

std::mt19937 &inputRng() {
  static std::mt19937 rng{std::random_device{}()};
  return rng;
}
}

int ConstellationGameModule::pickAnyConstellation(double x, double y,
                                                  const StelProjectorP &prj) {
  int bestIdx = -1;
  // StelProjector coordinates are device pixels; scale the design-pixel
  // threshold so click targets are the same physical size on HiDPI screens.
  float bestDist =
      kPickThresholdPx * static_cast<float>(prj->getDevicePixelsPerPixel());
  const int n = static_cast<int>(constellationPositions_.size());
  for (int i = 0; i < n; ++i) {
    const Vec3d &skyPos = constellationPositions_[i];
    if (skyPos.normSquared() < 0.01)
      continue;
    Vec3d sp;
    if (!prj->projectCheck(skyPos, sp))
      continue;
    float dx = static_cast<float>(sp[0] - x);
    float dy = static_cast<float>(sp[1] - y);
    float d = std::sqrt(dx * dx + dy * dy);
    if (d < bestDist) {
      bestDist = d;
      bestIdx = i;
    }
  }
  return bestIdx;
}

// ---- Mouse & keyboard --------------------------------------------------

double
ConstellationGameModule::getCallOrder(StelModuleActionName actionName) const {
  if (actionName == StelModule::ActionDraw)
    return StelApp::getInstance()
               .getModuleMgr()
               .getModule("NebulaMgr")
               ->getCallOrder(actionName) +
           10.;
  if (actionName == StelModule::ActionHandleMouseClicks)
    return -11.;
  return 0.;
}

void ConstellationGameModule::handleMouseClicks(QMouseEvent *event) {
  if (!enabled_) {
    event->setAccepted(false);
    return;
  }

  if (event->type() != QEvent::MouseButtonPress ||
      event->button() != Qt::LeftButton) {
    event->setAccepted(false);
    return;
  }

  // Consume ALL left-clicks so stars are visible but not selectable.
  event->setAccepted(true);

  const StelProjectorP prj =
      StelApp::getInstance().getCore()->getProjection(StelCore::FrameJ2000);
  double mx = static_cast<double>(event->pos().x());
  double my = static_cast<double>(event->pos().y());

  // ---- Setup mode clicks ----
  if (setupStep_ != SetupStep::None) {
    int picked = pickAnyConstellation(mx, my, prj);
    if (picked < 0) {
      event->setAccepted(false);
      return;
    }

    if (setupStep_ == SetupStep::PickStart) {
      setupStartIdx_ = picked;
      if (useFinalVertex_)
        setupStep_ = SetupStep::PickTarget;
      else
        setupStep_ = SetupStep::PickBlocked;
      moveCameraTo(picked);
      qDebug() << "[ConstellationGame] Setup: start ="
               << QString::fromStdString(graph_->vertex_names_[picked]);
      event->setAccepted(true);
      return;
    } else if (setupStep_ == SetupStep::PickTarget) {
      if (picked == setupStartIdx_) {
        event->setAccepted(false);
        return;
      }
      setupTargetIdx_ = picked;
      setupUseTarget_ = true;
      setupStep_ = SetupStep::PickBlocked;
      moveCameraTo(picked);
      qDebug() << "[ConstellationGame] Setup: target ="
               << QString::fromStdString(graph_->vertex_names_[picked]);
      event->setAccepted(true);
      return;
    } else if (setupStep_ == SetupStep::PickBlocked) {
      if (picked == setupStartIdx_ || picked == setupTargetIdx_) {
        event->setAccepted(false);
        return;
      }
      // Toggle blocked
      setupBlocked_[picked] = setupBlocked_[picked] ? 0 : 1;
      qDebug() << "[ConstellationGame] Setup: toggled blocked"
               << QString::fromStdString(graph_->vertex_names_[picked])
               << (setupBlocked_[picked] ? "ON" : "OFF");
      event->setAccepted(true);
      return;
    }
    event->setAccepted(false);
    return;
  }

  // ---- Normal game clicks ----
  if (phase_ != Phase::Playing || !gameModel_) {
    event->setAccepted(false);
    return;
  }

  std::vector<int> legalMoves = gameModel_->getLegalMoves();
  int picked = pickConstellation(mx, my, prj, legalMoves);
  if (picked >= 0) {
    makeMove(picked);
    event->setAccepted(true);
    return;
  }
  event->setAccepted(false);
}

void ConstellationGameModule::handleKeys(QKeyEvent *event) {
  if (!enabled_ || event->type() != QEvent::KeyPress) {
    event->setAccepted(false);
    return;
  }

  // ---- Keyboard text entry (player names / typed moves) ----
  // Takes priority over every other shortcut while active so typed letters
  // (e.g. "x", "y", "u") land in the buffer instead of triggering hotkeys.
  if (textEntryMode_ != TextEntryMode::None) {
    if (event->key() == Qt::Key_Escape) {
      cancelTextEntry();
      event->setAccepted(true);
      return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      submitTextEntry();
      event->setAccepted(true);
      return;
    }
    if (event->key() == Qt::Key_Backspace) {
      if (!textEntryBuffer_.isEmpty())
        textEntryBuffer_.chop(1);
      event->setAccepted(true);
      return;
    }
    const QString text = event->text();
    if (!text.isEmpty() && text.at(0).isPrint() &&
        !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier |
                                Qt::MetaModifier))) {
      if (textEntryBuffer_.size() < 24)
        textEntryBuffer_ += text;
      event->setAccepted(true);
      return;
    }
    // Swallow anything else (e.g. bare modifier presses) while entry is open.
    event->setAccepted(true);
    return;
  }

  // Alt+Shift+N = start entering Player 1 / Player 2 names
  if (event->key() == Qt::Key_N && (event->modifiers() & Qt::AltModifier) &&
      (event->modifiers() & Qt::ShiftModifier) && setupStep_ == SetupStep::None) {
    beginTextEntry(TextEntryMode::Player1Name);
    qDebug() << "[ConstellationGame] Enter player names: type Player 1, "
                "Enter, then Player 2.";
    event->setAccepted(true);
    return;
  }

  // Alt+Shift+M = start typing moves by constellation name instead of
  // clicking; press again (or Esc while typing) to leave the mode.
  if (event->key() == Qt::Key_M && (event->modifiers() & Qt::AltModifier) &&
      (event->modifiers() & Qt::ShiftModifier) && setupStep_ == SetupStep::None) {
    if (phase_ == Phase::Playing) {
      beginTextEntry(TextEntryMode::ManualMove);
      qDebug() << "[ConstellationGame] Manual move entry: type a "
                  "constellation abbreviation, Enter to move.";
    }
    event->setAccepted(true);
    return;
  }

  // Setup mode is a small state machine:
  // PickStart -> (optional) PickTarget -> PickBlocked -> Enter to confirm.
  if (setupStep_ != SetupStep::None) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      if (setupStep_ == SetupStep::PickTarget) {
        // Skip target selection — no target
        setupUseTarget_ = false;
        setupStep_ = SetupStep::PickBlocked;
        qDebug() << "[ConstellationGame] Setup: no target, pick blocked.";
        event->setAccepted(true);
        return;
      }
      if (setupStep_ == SetupStep::PickBlocked && setupStartIdx_ >= 0) {
        // Finalize setup
        constellationgame::GameStateModel::GameConfig config;
        config.initial_constellation = setupStartIdx_;
        if (setupUseTarget_ && setupTargetIdx_ >= 0)
          config.target_constellation = setupTargetIdx_;
        config.blocked_constellations = setupBlocked_;
        gameModel_->initializeGame(config);

        setupStep_ = SetupStep::None;
        currentPlayer_ = 1;
        phase_ = Phase::Playing;
        analysisValid_ = false;
        statusMessage_.clear();
        moveHistory_.clear();
        moveHistory_.push_back(setupStartIdx_);
        initialBlocked_ = setupBlocked_; // save for display

        runAnalysis();
        moveCameraTo(setupStartIdx_);
        qDebug() << "[ConstellationGame] Custom game started.";
        event->setAccepted(true);
        return;
      }
    }
    if (event->key() == Qt::Key_Escape) {
      setupStep_ = SetupStep::None;
      phase_ = Phase::Idle;
      event->setAccepted(true);
      return;
    }
    event->setAccepted(false);
    return;
  }

  // U = double node budget, Shift+U = halve node budget
  if (event->key() == Qt::Key_U &&
      !(event->modifiers() & Qt::ControlModifier)) {
    if (event->modifiers() & Qt::ShiftModifier) {
      solverNodeLimit_ = std::max(1, solverNodeLimit_ / 2);
      qDebug() << "[ConstellationGame] Solver nodes (halve) ="
               << solverNodeLimit_;
    } else {
      solverNodeLimit_ = std::min(solverNodeLimit_ * 2, 100000000);
      qDebug() << "[ConstellationGame] Solver nodes (double) ="
               << solverNodeLimit_;
    }
    if (phase_ == Phase::Playing)
      runAnalysis();
    event->setAccepted(true);
    return;
  }

  // Alt+Shift+L = toggle graph type (point ↔ line adjacency), reload and
  // restart
  if (event->key() == Qt::Key_L && (event->modifiers() & Qt::AltModifier) &&
      (event->modifiers() & Qt::ShiftModifier)) {
    useLineGraph_ = !useLineGraph_;
    qDebug() << "[ConstellationGame] Switching to"
             << (useLineGraph_ ? "line" : "point") << "adjacency graph";
    loadConstellationGraph();
    if (graph_) {
      gameModel_ = std::make_unique<constellationgame::GameStateModel>(*graph_);
      positionsCached_ = false;
      startRandomGame();
    } else {
      qWarning() << "[ConstellationGame] Failed to load graph after toggle!";
    }
    event->setAccepted(true);
    return;
  }

  // Alt+F = toggle final vertex (target) setting
  if (event->key() == Qt::Key_F && (event->modifiers() & Qt::AltModifier) &&
      !(event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
    useFinalVertex_ = !useFinalVertex_;
    qDebug() << "[ConstellationGame] Final vertex:"
             << (useFinalVertex_ ? "ON" : "OFF") << "- restarting random game";
    if (graph_ && gameModel_)
      startRandomGame();
    event->setAccepted(true);
    return;
  }

  // X = make best-evaluation random move (uniformly among moves with best eval)
  if (event->key() == Qt::Key_X &&
      !(event->modifiers() &
        (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier))) {
    if (phase_ == Phase::Playing && gameModel_) {
      auto sorted = sortedEvaluations();
      if (!sorted.empty()) {
        // Find all moves tied with the best evaluation
        const auto &best = sorted[0];
        std::vector<int> bestMoves;
        for (const auto &ev : sorted) {
          if (ev.is_winning_move_ != best.is_winning_move_)
            break;
          if (ev.is_depth_exact_ != best.is_depth_exact_)
            break;
          if (ev.depth_to_end_ != best.depth_to_end_)
            break;
          bestMoves.push_back(ev.move_);
        }
        std::uniform_int_distribution<int> dist(
            0, static_cast<int>(bestMoves.size()) - 1);
        makeMove(bestMoves[dist(inputRng())]);
      }
    }
    event->setAccepted(true);
    return;
  }

  // Y = make completely arbitrary random move among all legal moves
  if (event->key() == Qt::Key_Y &&
      !(event->modifiers() &
        (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier))) {
    if (phase_ == Phase::Playing && gameModel_) {
      std::vector<int> legal = gameModel_->getLegalMoves();
      if (!legal.empty()) {
        std::uniform_int_distribution<int> dist(
            0, static_cast<int>(legal.size()) - 1);
        makeMove(legal[dist(inputRng())]);
      }
    }
    event->setAccepted(true);
    return;
  }

  // Alt+Z = undo last move
  if (event->key() == Qt::Key_Z && (event->modifiers() & Qt::AltModifier) &&
      !(event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
    undoMove();
    event->setAccepted(true);
    return;
  }

  event->setAccepted(false);
}

int ConstellationGameModule::pickConstellation(
    double x, double y, const StelProjectorP &prj,
    const std::vector<int> &candidates) {
  int bestIdx = -1;
  float bestDist =
      kPickThresholdPx * static_cast<float>(prj->getDevicePixelsPerPixel());
  for (int idx : candidates) {
    if (idx < 0 || idx >= static_cast<int>(constellationPositions_.size()))
      continue;
    const Vec3d &skyPos = constellationPositions_[idx];
    if (skyPos.normSquared() < 0.01)
      continue;
    Vec3d sp;
    if (!prj->projectCheck(skyPos, sp))
      continue;
    float dx = static_cast<float>(sp[0] - x);
    float dy = static_cast<float>(sp[1] - y);
    float d = std::sqrt(dx * dx + dy * dy);
    if (d < bestDist) {
      bestDist = d;
      bestIdx = idx;
    }
  }
  return bestIdx;
}

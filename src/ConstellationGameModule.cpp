/*
 * Constellation Game Plugin for Stellarium
 * Copyright (C) 2026 akinshchikov
 *
 * Core plugin lifecycle and game-state orchestration.
 * Rendering, input handling, and Stellarium view/data setup live in separate
 * translation units to keep this file focused and easier to navigate.
 */

#include "StelApp.hpp"
#include "StelModuleMgr.hpp"
#include "StelMovementMgr.hpp"
#include "StelTranslator.hpp"

#include "ConstellationGameModule.hpp"
#include "GameStateModel.hpp"

#include <QDebug>
#include <algorithm>
#include <map>
#include <set>

// ---- Qt plugin glue ---------------------------------------------------
StelModule *ConstellationGameStelPluginInterface::getStelModule() const {
  return new ConstellationGameModule();
}

StelPluginInfo ConstellationGameStelPluginInterface::getPluginInfo() const {
  StelPluginInfo info;
  info.id = "ConstellationGame";
  info.displayedName = "Constellation Game";
  info.authors = "akinshchikov";
  info.contact = "https://github.com/akinshchikov/stellarium-uvg-plugin";
  info.description = "Interactive two-player graph game on IAU constellations, "
                     "powered by uvg-solver.";
  info.version = "0.1.0";
  info.license = "GPL-2.0+";
  return info;
}

// ---- ConstellationGameModule (core lifecycle/game flow) -------------

void ConstellationGameModule::init() {
  qDebug() << "[ConstellationGame] Initializing Constellation Game v0.1.0";

  loadConstellationGraph();

  if (graph_) {
    gameModel_ = std::make_unique<constellationgame::GameStateModel>(*graph_);
    qDebug() << "[ConstellationGame] Graph loaded:"
             << graph_->vertex_names_.size() << "constellations";
  } else {
    qWarning() << "[ConstellationGame] Failed to load constellation graph!";
  }

  addAction("actionToggle_ConstellationGame", N_("Constellation Game"),
            N_("Toggle constellation game overlay"), "enabled", "Alt+G");
  addAction("actionSetup_ConstellationGame", N_("Constellation Game"),
            N_("Set up custom game"), this, "startNewGameWithConfig()",
            "Alt+Shift+C");
  addAction("actionRandom_ConstellationGame", N_("Constellation Game"),
            N_("Random game"), this, "startRandomGame()", "Alt+Shift+R");

  setEnabled(true);

  qDebug() << "[ConstellationGame] Ready. Alt+G toggle | Alt+Shift+C setup | "
              "Alt+Shift+R random";
}

// ---- Enable/disable ----------------------------------------------------

void ConstellationGameModule::setEnabled(bool b) {
  if (enabled_ == b)
    return;
  enabled_ = b;
  if (enabled_ && phase_ == Phase::Idle && graph_ &&
      setupStep_ == SetupStep::None) {
    startRandomGame();
  }
  if (!enabled_) {
    phase_ = Phase::Idle;
    setupStep_ = SetupStep::None;
    analysisValid_ = false;
  }
  emit enabledChanged(enabled_);
}

void ConstellationGameModule::undoMove() {
  if (!gameModel_ || (phase_ != Phase::Playing && phase_ != Phase::GameOver))
    return;
  if (moveHistory_.size() < 2)
    return; // Don't undo initial position

  const bool undoFromTerminalPosition = (phase_ == Phase::GameOver);
  moveHistory_.pop_back();
  int prevIdx = moveHistory_.back();
  // Rewind gameModel_ to previous state
  gameModel_->rewindToMove(moveHistory_);

  if (undoFromTerminalPosition) {
    // In a terminal position `currentPlayer_` is the winner (the side that just
    // moved). After undoing that move, it is that same player's turn again.
    phase_ = Phase::Playing;
  } else {
    // In a non-terminal position `currentPlayer_` has already been advanced to
    // the side-to-move. Undo restores the previous mover's turn.
    currentPlayer_ = (currentPlayer_ == 1) ? 2 : 1;
  }

  analysisValid_ = false;
  runAnalysis();
  moveCameraTo(prevIdx);
  statusMessage_.clear();
}

// ---- Game flow ---------------------------------------------------------

void ConstellationGameModule::startNewGameWithConfig() {
  if (!graph_ || !gameModel_)
    return;
  if (!positionsCached_)
    buildPositionCache();
  configureView();

  // Enter setup mode: pick start
  phase_ = Phase::Idle;
  setupStep_ = SetupStep::PickStart;
  setupStartIdx_ = -1;
  setupTargetIdx_ = -1;
  setupBlocked_.clear();
  setupBlocked_.resize(graph_->vertex_names_.size(), 0);
  setupUseTarget_ = false;
  analysisValid_ = false;
  statusMessage_.clear();
  moveHistory_.clear();

  if (!enabled_)
    setEnabled(true);

  qDebug() << "[ConstellationGame] Setup mode: click start constellation.";
}

void ConstellationGameModule::startRandomGame() {
  if (!graph_ || !gameModel_)
    return;
  if (!positionsCached_)
    buildPositionCache();
  configureView();

  setupStep_ = SetupStep::None;

  uvg::GameState randState =
      uvg::build_random_game_state(graph_->adjacency_list_, useFinalVertex_, 3);

  constellationgame::GameStateModel::GameConfig config;
  config.initial_constellation = randState.current_vertex_;
  if (randState.has_final_vertex())
    config.target_constellation = randState.final_vertex_;
  gameModel_->initializeGame(config);

  currentPlayer_ = 1;
  phase_ = Phase::Playing;
  analysisValid_ = false;
  statusMessage_.clear();
  moveHistory_.clear();
  moveHistory_.push_back(randState.current_vertex_);
  initialBlocked_.clear(); // random games have no blocked vertices

  if (!enabled_)
    setEnabled(true);

  runAnalysis();
  moveCameraTo(randState.current_vertex_);

  QString startName =
      QString::fromStdString(graph_->vertex_names_[randState.current_vertex_]);
  QString msg = "Random game at " + startName;
  if (randState.has_final_vertex())
    msg += " → target " + QString::fromStdString(
                              graph_->vertex_names_[randState.final_vertex_]);
  qDebug() << "[ConstellationGame]" << msg;
}

void ConstellationGameModule::resetGame() {
  if (gameModel_) {
    gameModel_->resetGame();
    currentPlayer_ = 1;
    phase_ = Phase::Playing;
    analysisValid_ = false;
    statusMessage_.clear();
    moveHistory_.clear();
    moveHistory_.push_back(gameModel_->currentConstellation());
    // initialBlocked_ kept from original game start
    runAnalysis();
    moveCameraTo(gameModel_->currentConstellation());
  }
}

void ConstellationGameModule::makeMove(int idx) {
  if (!gameModel_ || phase_ != Phase::Playing)
    return;

  QString fromName =
      gameModel_->getConstellationName(gameModel_->currentConstellation());
  if (!gameModel_->makeMove(idx))
    return;

  moveHistory_.push_back(idx);

  QString toName = gameModel_->getConstellationName(idx);
  qDebug() << "[ConstellationGame] P" << currentPlayer_ << fromName << "->"
           << toName;

  if (gameModel_->isGameOver()) {
    phase_ = Phase::GameOver;
    if (gameModel_->reachedTarget())
      statusMessage_ = QString("%1 wins — reached target!")
                            .arg(playerDisplayName(currentPlayer_));
    else
      statusMessage_ = QString("%1 wins — opponent trapped!")
                            .arg(playerDisplayName(currentPlayer_));
    qDebug() << "[ConstellationGame]" << statusMessage_;
  } else {
    currentPlayer_ = (currentPlayer_ == 1) ? 2 : 1;
  }

  analysisValid_ = false;
  runAnalysis();
  moveCameraTo(idx);
}

void ConstellationGameModule::runAnalysis() {
  if (!gameModel_ || phase_ != Phase::Playing)
    return;

  uvg::SearchParams params;
  params.node_limit_ = solverNodeLimit_;

  currentAnalysis_ = uvg::analyze_position(
      gameModel_->getState(), gameModel_->getAdjacencyList(), params);
  analysisValid_ = true;
}

void ConstellationGameModule::moveCameraTo(int idx) {
  if (idx < 0 || idx >= static_cast<int>(constellationPositions_.size()))
    return;
  const Vec3d &pos = constellationPositions_[idx];
  if (pos.normSquared() < 0.01)
    return;

  StelMovementMgr *mvmgr = GETSTELMODULE(StelMovementMgr);
  if (mvmgr) {
    mvmgr->moveToJ2000(pos, mvmgr->mountFrameToJ2000(Vec3d(0., 0., 1.)), 0.7f);
    mvmgr->zoomTo(70.0, 0.7f);
  }
}

// ---- Keyboard text entry (player names / typed moves) ------------------

void ConstellationGameModule::beginTextEntry(TextEntryMode mode) {
  textEntryMode_ = mode;
  textEntryBuffer_.clear();
  textEntryError_.clear();
}

void ConstellationGameModule::cancelTextEntry() {
  textEntryMode_ = TextEntryMode::None;
  textEntryBuffer_.clear();
  textEntryError_.clear();
}

void ConstellationGameModule::submitTextEntry() {
  switch (textEntryMode_) {
  case TextEntryMode::Player1Name: {
    const QString trimmed = textEntryBuffer_.trimmed();
    if (!trimmed.isEmpty())
      player1Name_ = trimmed;
    textEntryBuffer_.clear();
    textEntryMode_ = TextEntryMode::Player2Name;
    break;
  }
  case TextEntryMode::Player2Name: {
    const QString trimmed = textEntryBuffer_.trimmed();
    if (!trimmed.isEmpty())
      player2Name_ = trimmed;
    textEntryBuffer_.clear();
    textEntryMode_ = TextEntryMode::None;
    qDebug() << "[ConstellationGame] Players:" << playerDisplayName(1) << "vs"
             << playerDisplayName(2);
    break;
  }
  case TextEntryMode::ManualMove: {
    const QString typed = textEntryBuffer_.trimmed();
    textEntryBuffer_.clear();
    if (typed.isEmpty())
      break;
    if (!tryManualMove(typed))
      textEntryError_ = QString("Not a legal move: %1").arg(typed);
    else
      textEntryError_.clear();
    // Stays in ManualMove mode so the next move can be typed right away.
    break;
  }
  case TextEntryMode::None:
    break;
  }
}

int ConstellationGameModule::lookupTypedConstellation(
    const QString &raw) const {
  if (!gameModel_)
    return -1;
  const QString t = raw.trimmed();
  if (t.isEmpty())
    return -1;
  // Try as typed, then a couple of common case variants (IAU abbreviations
  // are stored capitalized, e.g. "Ori", but typing is case-insensitive).
  int idx = gameModel_->getConstellationIndex(t);
  if (idx < 0)
    idx = gameModel_->getConstellationIndex(t.left(1).toUpper() +
                                            t.mid(1).toLower());
  if (idx < 0)
    idx = gameModel_->getConstellationIndex(t.toUpper());
  return idx;
}

bool ConstellationGameModule::tryManualMove(const QString &rawName) {
  if (!gameModel_ || phase_ != Phase::Playing)
    return false;
  int idx = lookupTypedConstellation(rawName);
  if (idx < 0)
    return false;
  std::vector<int> legal = gameModel_->getLegalMoves();
  if (std::find(legal.begin(), legal.end(), idx) == legal.end())
    return false;
  makeMove(idx); // already advances the camera via moveCameraTo()
  return true;
}

QString ConstellationGameModule::playerDisplayName(int player) const {
  if (player == 1)
    return player1Name_.isEmpty() ? QString("Player 1") : player1Name_;
  return player2Name_.isEmpty() ? QString("Player 2") : player2Name_;
}

// ---- Vertex classification ---------------------------------------------

std::vector<ConstellationGameModule::VertexState>
ConstellationGameModule::classifyVertices() const {
  const int n = static_cast<int>(graph_->vertex_names_.size());
  std::vector<VertexState> states(n, VertexState::Disconnected);

  if (!gameModel_)
    return states;

  const auto &gs = gameModel_->getState();
  const int current = gs.current_vertex_;

  std::vector<int> legalMoves = gs.get_moves(gameModel_->getAdjacencyList());
  std::set<int> legalSet(legalMoves.begin(), legalMoves.end());

  // Build a set of visited vertices from move history
  std::set<int> visitedSet(moveHistory_.begin(), moveHistory_.end());

  std::map<int, const uvg::MoveEvaluation *> evalMap;
  if (analysisValid_) {
    for (const auto &ev : currentAnalysis_.move_evaluations_)
      evalMap[ev.move_] = &ev;
  }

  for (int i = 0; i < n; ++i) {
    if (i == current) {
      states[i] = VertexState::Current;
    } else if (legalSet.count(i)) {
      auto it = evalMap.find(i);
      // The win/loss verdict is always exact (matching algorithm), but the
      // node-budget-limited search doesn't always pin down the exact
      // distance to the end. Only reveal WIN/LOSS once depth is resolved
      // exactly — otherwise this reads as "we haven't finished counting
      // yet", not a real move classification.
      if (it != evalMap.end() && it->second->depth_to_end_ > 0 &&
          it->second->is_depth_exact_)
        states[i] = it->second->is_winning_move_ ? VertexState::LegalWin
                                                 : VertexState::LegalLoss;
      else
        states[i] = VertexState::LegalUnknown;
    } else if (i < static_cast<int>(gs.reachable_vertices_.size()) &&
               gs.reachable_vertices_[i] == 1) {
      states[i] = VertexState::Reachable;
    } else if (i < static_cast<int>(initialBlocked_.size()) &&
               initialBlocked_[i]) {
      states[i] = VertexState::Blocked;
    } else if (visitedSet.count(i)) {
      states[i] = VertexState::Visited;
    } else {
      states[i] = VertexState::Disconnected;
    }
  }
  return states;
}

std::vector<uvg::MoveEvaluation>
ConstellationGameModule::sortedEvaluations() const {
  if (!analysisValid_)
    return {};

  std::vector<uvg::MoveEvaluation> evals = currentAnalysis_.move_evaluations_;

  std::sort(evals.begin(), evals.end(),
            [](const uvg::MoveEvaluation &a, const uvg::MoveEvaluation &b) {
              // Win earlier > Win later > Lose later > Lose earlier
              if (a.is_winning_move_ != b.is_winning_move_)
                return a.is_winning_move_ > b.is_winning_move_;
              if (a.is_winning_move_) {
                // Wins: shorter depth is better; exact beats inexact at same
                // depth
                if (a.depth_to_end_ != b.depth_to_end_)
                  return a.depth_to_end_ < b.depth_to_end_;
                return a.is_depth_exact_ > b.is_depth_exact_;
              } else {
                // Losses: longer depth is better (delay loss); inexact beats
                // exact at same depth since inexact depth is only a lower bound
                if (a.depth_to_end_ != b.depth_to_end_)
                  return a.depth_to_end_ > b.depth_to_end_;
                return a.is_depth_exact_ < b.is_depth_exact_;
              }
            });
  return evals;
}

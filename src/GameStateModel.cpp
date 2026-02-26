/*
 * Constellation Game Plugin for Stellarium
 * Copyright (C) 2026 akinshchikov
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 */

#include "GameStateModel.hpp"
#include <algorithm>

namespace constellationgame {

void GameStateModel::rewindToMove(const std::vector<int> &moveHistory) {
  // History is stored as [initial, move1, move2, ...]. Nothing to rewind if it
  // does not contain at least the initial vertex.
  if (moveHistory.empty())
    return;

  int initial = moveHistory.front();
  std::vector<int> moves;
  if (moveHistory.size() > 1)
    moves.assign(moveHistory.begin() + 1, moveHistory.end());

  std::optional<int> final_idx;
  if (current_config_.target_constellation.has_value())
    final_idx = current_config_.target_constellation.value();

  std::vector<uint8_t> blocked = current_config_.blocked_constellations;
  if (blocked.empty())
    blocked.resize(graph_.vertex_names_.size(), 0);

  state_ = uvg::build_game_state(adjacency_list_, initial, final_idx, moves,
                                 blocked);
  turn_count_ = static_cast<int>(moveHistory.size()) - 1;
  emit gameStateChanged();
}

GameStateModel::GameStateModel(const uvg::Graph &graph, QObject *parent)
    : QObject(parent), graph_(graph) {
  adjacency_list_ = graph_.adjacency_list_;
}

void GameStateModel::initializeGame(const GameConfig &config) {
  if (config.initial_constellation < 0 ||
      config.initial_constellation >=
          static_cast<int>(graph_.vertex_names_.size())) {
    throw std::invalid_argument("Invalid initial constellation index");
  }

  current_config_ = config;
  turn_count_ = 0;

  std::optional<int> final_idx;
  if (config.target_constellation.has_value()) {
    final_idx = config.target_constellation.value();
    if (final_idx < 0 ||
        final_idx >= static_cast<int>(graph_.vertex_names_.size())) {
      throw std::invalid_argument("Invalid target constellation index");
    }
  }

  std::vector<uint8_t> blocked = config.blocked_constellations;
  if (blocked.empty()) {
    blocked.resize(graph_.vertex_names_.size(), 0);
  }

  state_ = uvg::build_game_state(adjacency_list_, config.initial_constellation,
                                 final_idx, {}, blocked);

  emit gameReset();
  emit gameStateChanged();
}

bool GameStateModel::makeMove(int constellation_index) {
  if (isGameOver())
    return false;

  auto legal_moves = getLegalMoves();
  if (std::find(legal_moves.begin(), legal_moves.end(), constellation_index) ==
      legal_moves.end())
    return false;

  int prev = state_.current_vertex_;
  state_ = state_.make_move(adjacency_list_, constellation_index);
  turn_count_++;

  emit moveMade(prev, constellation_index);
  emit gameStateChanged();

  if (isGameOver())
    emit gameEnded(reachedTarget());

  return true;
}

void GameStateModel::resetGame() {
  if (current_config_.initial_constellation >= 0)
    initializeGame(current_config_);
}

int GameStateModel::currentConstellation() const {
  return state_.current_vertex_;
}

std::optional<int> GameStateModel::targetConstellation() const {
  if (state_.final_vertex_ >= 0)
    return state_.final_vertex_;
  return std::nullopt;
}

std::vector<int> GameStateModel::getLegalMoves() const {
  return state_.get_moves(adjacency_list_);
}
std::vector<int> GameStateModel::getReachableConstellations() const {
  return getLegalMoves();
}

std::vector<int> GameStateModel::getVisitedConstellations() const {
  std::vector<int> visited;
  for (size_t i = 0; i < state_.reachable_vertices_.size(); ++i) {
    if (state_.reachable_vertices_[i] == 0 &&
        static_cast<int>(i) != state_.current_vertex_) {
      visited.push_back(static_cast<int>(i));
    }
  }
  return visited;
}

std::vector<int> GameStateModel::getBlockedConstellations() const {
  std::vector<int> blocked;
  for (size_t i = 0; i < current_config_.blocked_constellations.size(); ++i) {
    if (current_config_.blocked_constellations[i] != 0)
      blocked.push_back(static_cast<int>(i));
  }
  return blocked;
}

bool GameStateModel::isGameOver() const {
  if (state_.ended_by_reaching_final_)
    return true;
  return state_.get_moves(adjacency_list_).empty();
}

bool GameStateModel::reachedTarget() const {
  return state_.ended_by_reaching_final_;
}
int GameStateModel::getTurnNumber() const { return turn_count_; }

QString GameStateModel::getConstellationName(int index) const {
  if (index < 0 || index >= static_cast<int>(graph_.vertex_names_.size()))
    return "";
  return QString::fromStdString(graph_.vertex_names_[index]);
}

int GameStateModel::getConstellationIndex(const QString &name) const {
  try {
    return uvg::get_vertex_index(graph_, name.toStdString());
  } catch (const std::invalid_argument &) {
    return -1;
  }
}

} // namespace constellationgame

/*
 * Constellation Game Plugin for Stellarium
 * Copyright (C) 2026 akinshchikov
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 */

#ifndef CONSTELLATIONGAME_GAMESTATEMODEL_HPP
#define CONSTELLATIONGAME_GAMESTATEMODEL_HPP

#include <QObject>
#include <QString>
#include <memory>
#include <optional>
#include <uvg/game_state.h>
#include <uvg/graph.h>
#include <vector>

namespace constellationgame {

//! Wraps uvg-solver GameState with Qt signals/slots.
class GameStateModel : public QObject {
  Q_OBJECT

public:
  struct GameConfig {
    int initial_constellation = -1;
    std::optional<int> target_constellation;
    std::vector<uint8_t> blocked_constellations;
  };

  explicit GameStateModel(const uvg::Graph &graph, QObject *parent = nullptr);

  void initializeGame(const GameConfig &config);
  bool makeMove(int constellation_index);
  void resetGame();
  // Rewind state to a given move history (initial + moves)
  void rewindToMove(const std::vector<int> &moveHistory);

  int currentConstellation() const;
  std::optional<int> targetConstellation() const;
  std::vector<int> getLegalMoves() const;
  std::vector<int> getReachableConstellations() const;
  std::vector<int> getVisitedConstellations() const;
  std::vector<int> getBlockedConstellations() const;
  bool isGameOver() const;
  bool reachedTarget() const;
  int getTurnNumber() const;
  QString getConstellationName(int index) const;
  int getConstellationIndex(const QString &name) const;

  const uvg::GameState &getState() const { return state_; }
  const uvg::AdjList &getAdjacencyList() const { return adjacency_list_; }

signals:
  void moveMade(int from_constellation, int to_constellation);
  void gameStateChanged();
  void gameReset();
  void gameEnded(bool reached_target);

private:
  const uvg::Graph &graph_;
  uvg::GameState state_;
  uvg::AdjList adjacency_list_;
  GameConfig current_config_;
  int turn_count_ = 0;
};

} // namespace constellationgame

#endif // CONSTELLATIONGAME_GAMESTATEMODEL_HPP

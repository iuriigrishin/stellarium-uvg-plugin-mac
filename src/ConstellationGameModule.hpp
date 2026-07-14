/*
 * Constellation Game Plugin for Stellarium
 * Copyright (C) 2026 akinshchikov
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Suite 500, Boston, MA  02110-1335, USA.
 */

#ifndef CONSTELLATIONGAMEMODULE_HPP
#define CONSTELLATIONGAMEMODULE_HPP

#include "StelModule.hpp"
#include "StelProjectorType.hpp"
#include "VecMath.hpp"

#include <QFont>
#include <QObject>
#include <QString>
#include <QTimer>
#include <map>
#include <memory>
#include <vector>

#include <uvg/game_state.h>
#include <uvg/graph.h>
#include <uvg/random_game_initializer.h>
#include <uvg/solver.h>

// Forward declarations
class StelCore;

namespace constellationgame {
class GameStateModel;
}

//! @class ConstellationGameModule
//! Stellarium plugin: interactive two-player graph game on IAU constellations.
//! Players alternate clicking adjacent constellations.  Whoever has no legal
//! move loses.  Optionally a target constellation can be set, reaching it wins.
class ConstellationGameModule : public StelModule {
  Q_OBJECT
  Q_PROPERTY(bool enabled READ isEnabled WRITE setEnabled NOTIFY enabledChanged)

public:
  ConstellationGameModule();
  ~ConstellationGameModule() override;

  // ---- StelModule interface ----
  void init() override;
  void draw(StelCore *core) override;
  void update(double deltaTime) override;
  double getCallOrder(StelModuleActionName actionName) const override;
  void handleMouseClicks(class QMouseEvent *event) override;
  void handleKeys(class QKeyEvent *event) override;

  bool isEnabled() const { return enabled_; }

public slots:
  void setEnabled(bool b);
  void startNewGameWithConfig();
  void startRandomGame();
  void resetGame();

signals:
  void enabledChanged(bool);

private:
  // Game phases
  enum class Phase { Idle, Playing, GameOver };

  // Setup mode: picking start/target/blocked interactively
  enum class SetupStep { None, PickStart, PickTarget, PickBlocked, Ready };

  // Keyboard text-entry mode: player renaming and typed (non-click) moves
  enum class TextEntryMode { None, Player1Name, Player2Name, ManualMove };

  // Drawing helpers
  void configureView();
  void drawSkyOverlay(StelCore *core);
  void drawHUD(StelCore *core);
  void drawControlsLegend(StelCore *core);
  void drawPath(StelCore *core, class StelPainter &painter,
                const StelProjectorP &prj);
  void drawEdge(class StelPainter &painter, const Vec3d &from, const Vec3d &to);

  // Game logic
  void loadConstellationGraph();
  void buildPositionCache();
  int pickConstellation(double x, double y, const StelProjectorP &prj,
                        const std::vector<int> &candidates);
  int pickAnyConstellation(double x, double y, const StelProjectorP &prj);
  void makeMove(int constellation_index);
  void undoMove();
  void runAnalysis();
  void moveCameraTo(int constellation_index);

  // Keyboard text entry: player names + typed moves
  void beginTextEntry(TextEntryMode mode);
  void cancelTextEntry();
  void submitTextEntry();
  bool tryManualMove(const QString &rawName);
  int lookupTypedConstellation(const QString &raw) const;
  QString playerDisplayName(int player) const;

  // Classify every constellation for coloring
  enum class VertexState {
    Current,
    LegalWin,
    LegalLoss,
    LegalUnknown,
    Reachable,
    Visited,
    Blocked,
    Disconnected
  };
  std::vector<VertexState> classifyVertices() const;
  // Sorted evaluations (winning first, then by shortest depth)
  std::vector<uvg::MoveEvaluation> sortedEvaluations() const;

  // Graph & game model
  std::unique_ptr<uvg::Graph> graph_;
  std::unique_ptr<constellationgame::GameStateModel> gameModel_;

  // Constellation index → J2000 sky position (unit Vec3d)
  std::vector<Vec3d> constellationPositions_; // indexed by graph vertex index
  bool positionsCached_ = false;

  // Analysis (computed on each move)
  uvg::PositionAnalysis currentAnalysis_;
  bool analysisValid_ = false;

  // Solver node budget (user-configurable)
  int solverNodeLimit_ = 1024;

  // Graph type: false = point-adjacency (default), true = line-adjacency
  bool useLineGraph_ = false;

  // Game settings
  bool useFinalVertex_ = true; // whether games have a target constellation

  // State
  bool enabled_ = false;
  bool viewConfigured_ = false;
  Phase phase_ = Phase::Idle;
  int currentPlayer_ = 1; // 1 or 2
  QString statusMessage_;

  // Setup state
  SetupStep setupStep_ = SetupStep::None;
  int setupStartIdx_ = -1;
  int setupTargetIdx_ = -1;
  std::vector<uint8_t> setupBlocked_;
  bool setupUseTarget_ = false;

  // Initial blocked vertices (saved at game start for display)
  std::vector<uint8_t> initialBlocked_;

  // Move history (played path)
  std::vector<int> moveHistory_; // sequence of constellation indices visited

  // Player display names (typed via Alt+Shift+N; empty = default "Player N")
  QString player1Name_;
  QString player2Name_;

  // Keyboard text entry (player names / typed moves)
  TextEntryMode textEntryMode_ = TextEntryMode::None;
  QString textEntryBuffer_;
  QString textEntryError_;

  // Fonts
  QFont fontLarge_;
  QFont fontSmall_;
  QFont fontVertexLabel_;
  QFont fontVertexLabelCurrent_;

  // Animation
  float hoverPulse_ = 0.f; // 0..1 pulse for hover effect
  int hoveredConstellation_ = -1;
};

// ---- Plugin interface ---------------------------------------------------

#include "StelPluginInterface.hpp"

//! Plugin interface class for ConstellationGameModule
class ConstellationGameStelPluginInterface : public QObject,
                                             public StelPluginInterface {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID "org.stellarium.StelPluginInterface/2.0")
  Q_INTERFACES(StelPluginInterface)
public:
  StelModule *getStelModule() const override;
  StelPluginInfo getPluginInfo() const override;
  QObjectList getExtensionList() const override { return QObjectList(); }
};

#endif // CONSTELLATIONGAMEMODULE_HPP

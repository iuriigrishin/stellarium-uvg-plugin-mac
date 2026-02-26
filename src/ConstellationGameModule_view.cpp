/*
 * Constellation Game Plugin for Stellarium
 * Copyright (C) 2026 akinshchikov
 *
 * Stellarium environment setup and graph/position data loading.
 */

#include "AsterismMgr.hpp"
#include "ConstellationMgr.hpp"
#include "GridLinesMgr.hpp"
#include "LandscapeMgr.hpp"
#include "MilkyWay.hpp"
#include "NebulaMgr.hpp"
#include "SolarSystem.hpp"
#include "SporadicMeteorMgr.hpp"
#include "StarMgr.hpp"
#include "StelApp.hpp"
#include "StelCore.hpp"
#include "StelFileMgr.hpp"
#include "StelObject.hpp"
#include "StelMovementMgr.hpp"
#include "StelModuleMgr.hpp"
#include "StelSkyDrawer.hpp"

#include "ConstellationGameModule.hpp"

#include <QDebug>
#include <QFile>

// ---- View configuration ------------------------------------------------

void ConstellationGameModule::configureView() {
  if (viewConfigured_)
    return;
  viewConfigured_ = true;

  StelMovementMgr *mvmgr = GETSTELMODULE(StelMovementMgr);
  if (mvmgr)
    mvmgr->setEquatorialMount(true);

  LandscapeMgr *lmgr = GETSTELMODULE(LandscapeMgr);
  if (lmgr) {
    lmgr->setFlagLandscape(false);
    lmgr->setFlagAtmosphere(false);
    lmgr->setFlagFog(false);
    lmgr->setFlagCardinalPoints(false);
  }

  SolarSystem *ss = GETSTELMODULE(SolarSystem);
  if (ss) {
    ss->setFlagPlanets(false);
    ss->setFlagLabels(false);
    ss->setFlagHints(false);
    ss->setFlagOrbits(false);
    ss->setFlagTrails(false);
  }

  // Limit stars to brightest (mag ≤ 5.5 ≈ naked eye)
  StarMgr *smgr = GETSTELMODULE(StarMgr);
  if (smgr) {
    smgr->setFlagStars(true);
    smgr->setFlagLabels(false);
  }
  StelSkyDrawer *drawer = StelApp::getInstance().getCore()->getSkyDrawer();
  if (drawer) {
    drawer->setFlagStarMagnitudeLimit(true);
    drawer->setCustomStarMagnitudeLimit(5.5);
    drawer->setFlagNebulaMagnitudeLimit(true);
    drawer->setCustomNebulaMagnitudeLimit(-1.0); // hide all nebulae
    drawer->setFlagPlanetMagnitudeLimit(true);
    drawer->setCustomPlanetMagnitudeLimit(-99.0); // hide all planets
  }

  // Hide Milky Way, nebulae, sporadic meteors
  MilkyWay *mw = GETSTELMODULE(MilkyWay);
  if (mw)
    mw->setFlagShow(false);

  NebulaMgr *nmgr = GETSTELMODULE(NebulaMgr);
  if (nmgr) {
    nmgr->setFlagShow(false);
    nmgr->setFlagHints(false);
  }

  SporadicMeteorMgr *mmgr = GETSTELMODULE(SporadicMeteorMgr);
  if (mmgr)
    mmgr->setFlagShow(false);

  // Hide all grids and reference lines
  GridLinesMgr *glmgr = GETSTELMODULE(GridLinesMgr);
  if (glmgr)
    glmgr->setFlagGridlines(false);

  // Hide asterisms
  AsterismMgr *amgr = GETSTELMODULE(AsterismMgr);
  if (amgr) {
    amgr->setFlagLines(false);
    amgr->setFlagLabels(false);
    amgr->setFlagRayHelpers(false);
  }

  ConstellationMgr *cmgr = GETSTELMODULE(ConstellationMgr);
  if (cmgr) {
    cmgr->setFlagBoundaries(true);
    cmgr->setBoundariesColor(Vec3f(0.25f, 0.3f, 0.55f));
    cmgr->setFlagLines(false);
    cmgr->setFlagLabels(false);
    cmgr->setFlagArt(false);
  }

  qDebug() << "[ConstellationGame] View configured.";
}

// ---- Position cache ----------------------------------------------------

void ConstellationGameModule::buildPositionCache() {
  if (!graph_)
    return;

  const int n = static_cast<int>(graph_->vertex_names_.size());
  constellationPositions_.resize(n, Vec3d(0., 0., 0.));

  ConstellationMgr *cmgr = GETSTELMODULE(ConstellationMgr);
  if (!cmgr) {
    qWarning() << "[ConstellationGame] ConstellationMgr N/A";
    return;
  }

  StelCore *core = StelApp::getInstance().getCore();
  int found = 0;
  for (int i = 0; i < n; ++i) {
    QString abbr = QString::fromStdString(graph_->vertex_names_[i]);
    StelObjectP obj = cmgr->searchByID(abbr);
    if (!obj)
      obj = cmgr->searchByID(abbr.toUpper());
    if (!obj)
      obj = cmgr->searchByID(abbr.left(1).toUpper() + abbr.mid(1).toLower());
    if (obj) {
      constellationPositions_[i] = obj->getJ2000EquatorialPos(core);
      constellationPositions_[i].normalize();
      found++;
    } else {
      qWarning() << "[ConstellationGame] Missing:" << abbr;
    }
  }
  positionsCached_ = true;
  qDebug() << "[ConstellationGame] Cached" << found << "/" << n << "positions";
}

// ---- Graph loading -----------------------------------------------------

void ConstellationGameModule::loadConstellationGraph() {
  const QString suffix = useLineGraph_ ? "line" : "point";
  const QString dataFile =
      QString("modules/ConstellationGame/data/iau_constellations_88_%1.uvg")
          .arg(suffix);
  try {
    QString resolved = StelFileMgr::findFile(dataFile, StelFileMgr::File);
    if (!resolved.isEmpty()) {
      qDebug() << "[ConstellationGame] Loading graph from" << resolved;
      graph_ = std::make_unique<uvg::Graph>(
          uvg::load_graph_from_uvg1_file(resolved.toStdString()));
      return;
    }
  } catch (...) {
  }

  for (const QString &path :
       {QString("data/iau_constellations_88_%1.uvg").arg(suffix),
        QString("../data/iau_constellations_88_%1.uvg").arg(suffix)}) {
    if (QFile::exists(path)) {
      qDebug() << "[ConstellationGame] Loading graph from" << path;
      graph_ = std::make_unique<uvg::Graph>(
          uvg::load_graph_from_uvg1_file(path.toStdString()));
      return;
    }
  }
  qWarning() << "[ConstellationGame] Graph file not found:" << dataFile;
}

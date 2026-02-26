#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/.." && pwd)"

DEFAULT_STELLARIUM_VERSION="v25.4"
DEFAULT_STELLARIUM_DIR="/tmp/stellarium-src"
DEFAULT_PROFILE_DIR="/tmp/stellarium-home"

COMMAND="all"
STELLARIUM_VERSION="${DEFAULT_STELLARIUM_VERSION}"
STELLARIUM_DIR="${DEFAULT_STELLARIUM_DIR}"
BUILD_DIR=""
PROFILE_DIR="${DEFAULT_PROFILE_DIR}"
DISPLAY_NAME="${DISPLAY:-:1}"
RUN_TIMEOUT_SECONDS=""
JOBS=""
COPY_PLUGIN=0
NO_RUN=0

log() {
  printf '[stellarium-dev] %s\n' "$*"
}

die() {
  printf '[stellarium-dev] ERROR: %s\n' "$*" >&2
  exit 1
}

usage() {
  cat <<'EOF'
Usage:
  scripts/stellarium-dev.sh [command] [options]

Commands (default: all)
  all             Clone/register/configure/build Stellarium, prepare profile, run
  clone           Clone Stellarium checkout (if missing)
  register        Link/copy plugin into Stellarium and patch registration
  configure       Run Stellarium CMake configure with plugin-focused flags
  build           Build full Stellarium (target: stellarium)
  build-plugin    Build plugin only (target: ConstellationGame-static)
  prepare-profile Create isolated profile and enable plugin + copy data
  run             Run built Stellarium with isolated profile
  status          Show paths and detected state

Options
  --stellarium-dir DIR   Stellarium checkout path (default: /tmp/stellarium-src)
  --build-dir DIR        Stellarium build dir (default: <stellarium-dir>/build)
  --profile-dir DIR      Isolated HOME for test runs (default: /tmp/stellarium-home)
  --version TAG          Stellarium git tag for clone (default: v25.4)
  --jobs N              Build parallelism (default: auto)
  --display DISPLAY     DISPLAY for run command (default: current DISPLAY or :1)
  --timeout SEC         Timeout for 'run'/'all' (e.g. 20)
  --copy-plugin         Copy plugin sources into Stellarium instead of symlinking
  --no-run              With 'all', stop after build/profile prep
  -h, --help            Show this help

Examples
  ./scripts/stellarium-dev.sh all
  ./scripts/stellarium-dev.sh all --no-run
  ./scripts/stellarium-dev.sh all --stellarium-dir "$PWD/extern/stellarium"
  ./scripts/stellarium-dev.sh run --timeout 20
EOF
}

require_cmd() {
  command -v "$1" >/dev/null 2>&1 || die "Required command not found: $1"
}

default_jobs() {
  if command -v getconf >/dev/null 2>&1; then
    getconf _NPROCESSORS_ONLN 2>/dev/null && return 0
  fi
  if command -v nproc >/dev/null 2>&1; then
    nproc && return 0
  fi
  echo 4
}

parse_args() {
  while [[ $# -gt 0 ]]; do
    case "$1" in
      all|clone|register|configure|build|build-plugin|prepare-profile|run|status)
        COMMAND="$1"
        shift
        ;;
      --stellarium-dir)
        [[ $# -ge 2 ]] || die "Missing value for --stellarium-dir"
        STELLARIUM_DIR="$2"
        shift 2
        ;;
      --build-dir)
        [[ $# -ge 2 ]] || die "Missing value for --build-dir"
        BUILD_DIR="$2"
        shift 2
        ;;
      --profile-dir)
        [[ $# -ge 2 ]] || die "Missing value for --profile-dir"
        PROFILE_DIR="$2"
        shift 2
        ;;
      --version)
        [[ $# -ge 2 ]] || die "Missing value for --version"
        STELLARIUM_VERSION="$2"
        shift 2
        ;;
      --jobs)
        [[ $# -ge 2 ]] || die "Missing value for --jobs"
        JOBS="$2"
        shift 2
        ;;
      --display)
        [[ $# -ge 2 ]] || die "Missing value for --display"
        DISPLAY_NAME="$2"
        shift 2
        ;;
      --timeout)
        [[ $# -ge 2 ]] || die "Missing value for --timeout"
        RUN_TIMEOUT_SECONDS="$2"
        shift 2
        ;;
      --copy-plugin)
        COPY_PLUGIN=1
        shift
        ;;
      --no-run)
        NO_RUN=1
        shift
        ;;
      -h|--help)
        usage
        exit 0
        ;;
      *)
        die "Unknown argument: $1 (use --help)"
        ;;
    esac
  done
}

init_paths() {
  if [[ -z "${BUILD_DIR}" ]]; then
    BUILD_DIR="${STELLARIUM_DIR}/build"
  fi
  if [[ -z "${JOBS}" ]]; then
    JOBS="$(default_jobs)"
  fi
}

ensure_uvg_solver_submodule() {
  if [[ -f "${REPO_ROOT}/extern/uvg-solver/CMakeLists.txt" ]]; then
    return
  fi
  require_cmd git
  log "Initializing extern/uvg-solver submodule"
  git -C "${REPO_ROOT}" submodule update --init --recursive extern/uvg-solver
}

clone_stellarium() {
  require_cmd git
  if [[ -d "${STELLARIUM_DIR}/.git" ]]; then
    log "Stellarium checkout already exists: ${STELLARIUM_DIR}"
    return
  fi
  if [[ -e "${STELLARIUM_DIR}" ]]; then
    die "Path exists but is not a git checkout: ${STELLARIUM_DIR}"
  fi
  mkdir -p "$(dirname -- "${STELLARIUM_DIR}")"
  log "Cloning Stellarium ${STELLARIUM_VERSION} into ${STELLARIUM_DIR}"
  git clone --depth 1 --branch "${STELLARIUM_VERSION}" \
    --recurse-submodules --shallow-submodules \
    https://github.com/Stellarium/stellarium.git "${STELLARIUM_DIR}"
}

plugin_dest_path() {
  printf '%s/plugins/ConstellationGame' "${STELLARIUM_DIR}"
}

sync_plugin_into_stellarium() {
  local dest
  dest="$(plugin_dest_path)"

  [[ -d "${STELLARIUM_DIR}/plugins" ]] || die "Invalid Stellarium tree (missing plugins/): ${STELLARIUM_DIR}"

  if [[ "${COPY_PLUGIN}" -eq 1 ]]; then
    require_cmd rsync
    log "Copying plugin sources into Stellarium tree"
    mkdir -p "${dest}"
    rsync -a --delete \
      --exclude '.git' \
      --exclude 'build' \
      --exclude '.cache' \
      --exclude '.vscode' \
      "${REPO_ROOT}/" "${dest}/"
    return
  fi

  local repo_real
  repo_real="$(realpath "${REPO_ROOT}")"

  local do_copy_sync=0

  if [[ -e "${dest}" && ! -L "${dest}" ]]; then
    local dest_real
    dest_real="$(realpath "${dest}")"
    if [[ "${dest_real}" == "${repo_real}" ]]; then
      log "Plugin already located inside Stellarium tree: ${dest}"
      return
    fi
    if [[ -f "${dest}/CMakeLists.txt" ]] && grep -q 'ConstellationGame-static' "${dest}/CMakeLists.txt"; then
      do_copy_sync=1
    else
      die "Plugin destination exists and is not a symlink to this repo: ${dest} (use --copy-plugin or remove it)"
    fi
  fi

  if [[ "${do_copy_sync}" -eq 1 ]]; then
    require_cmd rsync
    log "Plugin destination is a copied ConstellationGame tree; updating it in place"
    rsync -a --delete \
      --exclude '.git' \
      --exclude 'build' \
      --exclude '.cache' \
      --exclude '.vscode' \
      "${REPO_ROOT}/" "${dest}/"
    return
  fi

  log "Symlinking plugin into Stellarium tree: ${dest} -> ${repo_real}"
  rm -f "${dest}"
  ln -s "${repo_real}" "${dest}"
}

ensure_add_plugin_cmake_entry() {
  local file="${STELLARIUM_DIR}/CMakeLists.txt"
  [[ -f "${file}" ]] || die "Missing ${file}"
  if grep -q 'ADD_PLUGIN(ConstellationGame 1)' "${file}"; then
    return
  fi
  if ! grep -q '^ADD_PLUGIN(SimpleDrawLine 0)' "${file}"; then
    die "Could not find SimpleDrawLine plugin anchor in ${file}"
  fi
  log "Patching Stellarium CMakeLists.txt to register ConstellationGame plugin"
  sed -i '/^ADD_PLUGIN(SimpleDrawLine 0)/a ADD_PLUGIN(ConstellationGame 1)' "${file}"
}

ensure_stelapp_import_block() {
  local file="${STELLARIUM_DIR}/src/core/StelApp.cpp"
  [[ -f "${file}" ]] || die "Missing ${file}"
  if grep -q 'USE_STATIC_PLUGIN_CONSTELLATIONGAME' "${file}"; then
    return
  fi

  log "Patching StelApp.cpp to Q_IMPORT_PLUGIN(ConstellationGameStelPluginInterface)"
  local tmp
  tmp="$(mktemp)"
  awk '
    BEGIN { inserted=0; in_simple_block=0 }
    {
      print $0
      if (inserted) next
      if ($0 ~ /^#ifdef USE_STATIC_PLUGIN_SIMPLEDRAWLINE$/) {
        in_simple_block=1
        next
      }
      if (in_simple_block && $0 ~ /^#endif$/) {
        print ""
        print "#ifdef USE_STATIC_PLUGIN_CONSTELLATIONGAME"
        print "Q_IMPORT_PLUGIN(ConstellationGameStelPluginInterface)"
        print "#endif"
        inserted=1
        in_simple_block=0
      }
    }
    END {
      if (!inserted) exit 17
    }
  ' "${file}" > "${tmp}" || {
    rm -f "${tmp}"
    die "Failed to patch ${file}: SimpleDrawLine import block not found"
  }
  mv "${tmp}" "${file}"
}

register_plugin() {
  sync_plugin_into_stellarium
  ensure_add_plugin_cmake_entry
  ensure_stelapp_import_block
}

configure_stellarium() {
  require_cmd cmake
  local args=(
    -S "${STELLARIUM_DIR}"
    -B "${BUILD_DIR}"
    -DENABLE_EXPORT_COMPILE_COMMANDS=1
    -DENABLE_SHOWMYSKY=OFF
    -DENABLE_XLSX=OFF
    -DUSE_PLUGIN_CONSTELLATIONGAME=ON
  )
  local disabled=(
    ANGLEMEASURE ARCHAEOLINES CALENDARS EQUATIONOFTIME EXOPLANETS
    LENSDISTORTIONESTIMATOR METEORSHOWERS MOSAICCAMERA NAVSTARS
    NEBULATEXTURES NOVAE OBSERVABILITY OCULARS ONLINEQUERIES
    POINTERCOORDINATES PULSARS QUASARS REMOTECONTROL REMOTESYNC
    SATELLITES SCENERY3D SKYCULTUREMAKER SOLARSYSTEMEDITOR SUPERNOVAE
    TELESCOPECONTROL TEXTUSERINTERFACE VTS HELLOSTELMODULE SIMPLEDRAWLINE
  )
  local name
  for name in "${disabled[@]}"; do
    args+=("-DUSE_PLUGIN_${name}=OFF")
  done
  log "Configuring Stellarium build: ${BUILD_DIR}"
  cmake "${args[@]}"
}

build_plugin() {
  require_cmd cmake
  log "Building ConstellationGame-static (jobs=${JOBS})"
  cmake --build "${BUILD_DIR}" --target ConstellationGame-static -j "${JOBS}"
}

build_stellarium() {
  require_cmd cmake
  log "Building stellarium (jobs=${JOBS})"
  cmake --build "${BUILD_DIR}" --target stellarium -j "${JOBS}"
}

enable_plugin_in_config() {
  local cfg="$1"
  mkdir -p "$(dirname -- "${cfg}")"

  if [[ ! -f "${cfg}" ]]; then
    local default_cfg="${STELLARIUM_DIR}/data/default_cfg.ini"
    if [[ -f "${default_cfg}" ]]; then
      cp "${default_cfg}" "${cfg}"
    else
      printf '[plugins_load_at_startup]\n' > "${cfg}"
    fi
  fi

  if grep -Eq '^[[:space:]]*ConstellationGame[[:space:]]*=' "${cfg}"; then
    sed -i -E 's/^[[:space:]]*ConstellationGame[[:space:]]*=.*/ConstellationGame                      = true/' "${cfg}"
    return
  fi

  if grep -q '^\[plugins_load_at_startup\]' "${cfg}"; then
    sed -i '/^\[plugins_load_at_startup\]/a ConstellationGame                      = true' "${cfg}"
  else
    printf '\n[plugins_load_at_startup]\nConstellationGame                      = true\n' >> "${cfg}"
  fi
}

ensure_ini_key() {
  local cfg="$1"
  local section="$2"
  local key="$3"
  local value="$4"

  if grep -Eq "^[[:space:]]*${key}[[:space:]]*=" "${cfg}"; then
    sed -i -E "s/^[[:space:]]*${key}[[:space:]]*=.*/${key} = ${value}/" "${cfg}"
    return
  fi

  if grep -q "^\\[${section}\\]" "${cfg}"; then
    sed -i "/^\\[${section}\\]/a ${key} = ${value}" "${cfg}"
  else
    printf '\n[%s]\n%s = %s\n' "${section}" "${key}" "${value}" >> "${cfg}"
  fi
}

enable_constellation_view_defaults_in_config() {
  local cfg="$1"
  ensure_ini_key "${cfg}" "viewing" "flag_constellation_drawing" "false"
  ensure_ini_key "${cfg}" "viewing" "flag_constellation_boundaries" "true"
}

prepare_profile() {
  local home_root="${PROFILE_DIR}"
  local stel_home="${home_root}/.stellarium"
  local data_dir="${stel_home}/modules/ConstellationGame/data"
  mkdir -p "${data_dir}" "${stel_home}/data" "${home_root}/.cache"
  cp "${REPO_ROOT}/data/"*.uvg "${data_dir}/"
  enable_plugin_in_config "${stel_home}/config.ini"
  enable_constellation_view_defaults_in_config "${stel_home}/config.ini"
  log "Prepared isolated profile: ${home_root}"
}

run_stellarium() {
  local exe="${BUILD_DIR}/src/stellarium"
  [[ -x "${exe}" ]] || die "Stellarium binary not found: ${exe} (run configure/build first)"

  prepare_profile
  log "Launching Stellarium with HOME=${PROFILE_DIR} DISPLAY=${DISPLAY_NAME}"
  if [[ -n "${RUN_TIMEOUT_SECONDS}" ]]; then
    local rc=0
    timeout "${RUN_TIMEOUT_SECONDS}s" env HOME="${PROFILE_DIR}" DISPLAY="${DISPLAY_NAME}" "${exe}" || rc=$?
    if [[ "${rc}" -ne 0 && "${rc}" -ne 124 ]]; then
      exit "${rc}"
    fi
    return 0
  fi
  env HOME="${PROFILE_DIR}" DISPLAY="${DISPLAY_NAME}" "${exe}"
}

status() {
  local dest
  dest="$(plugin_dest_path)"
  cat <<EOF
Repo:          ${REPO_ROOT}
Stellarium dir:${STELLARIUM_DIR}
Build dir:     ${BUILD_DIR}
Profile dir:   ${PROFILE_DIR}
Display:       ${DISPLAY_NAME}
Version tag:   ${STELLARIUM_VERSION}

Stellarium checkout: $([[ -d "${STELLARIUM_DIR}/.git" ]] && echo yes || echo no)
Plugin target path:  ${dest}
Plugin linked/copied:$([[ -e "${dest}" ]] && echo yes || echo no)
Configured build:    $([[ -f "${BUILD_DIR}/CMakeCache.txt" ]] && echo yes || echo no)
Binary exists:       $([[ -x "${BUILD_DIR}/src/stellarium" ]] && echo yes || echo no)
EOF
}

main() {
  parse_args "$@"
  init_paths

  case "${COMMAND}" in
    clone)
      ensure_uvg_solver_submodule
      clone_stellarium
      ;;
    register)
      ensure_uvg_solver_submodule
      register_plugin
      ;;
    configure)
      ensure_uvg_solver_submodule
      register_plugin
      configure_stellarium
      ;;
    build-plugin)
      build_plugin
      ;;
    build)
      build_stellarium
      ;;
    prepare-profile)
      prepare_profile
      ;;
    run)
      run_stellarium
      ;;
    status)
      status
      ;;
    all)
      ensure_uvg_solver_submodule
      clone_stellarium
      register_plugin
      configure_stellarium
      build_stellarium
      prepare_profile
      if [[ "${NO_RUN}" -eq 0 ]]; then
        run_stellarium
      else
        log "Setup complete (skipped run because --no-run was provided)"
      fi
      ;;
    *)
      die "Unhandled command: ${COMMAND}"
      ;;
  esac
}

main "$@"

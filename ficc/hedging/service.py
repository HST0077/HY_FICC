from __future__ import annotations

import importlib.util
import json
import os
import platform
import shutil
import subprocess
import sys
import sysconfig
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CORE = ROOT / "ir_pricing_engine"
_build_lock = threading.Lock()
_run_slots = threading.BoundedSemaphore(2)
_module = None


class EngineUnavailable(RuntimeError):
    pass


class InputError(ValueError):
    pass


def _sources() -> list[Path]:
    return [p for p in CORE.rglob("*") if p.suffix in {".hpp", ".cpp"} and "tests" not in p.parts]


def _stale(path: Path) -> bool:
    return not path.is_file() or any(path.stat().st_mtime < s.stat().st_mtime for s in _sources())


def _run_build(command: list[str]) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(command, capture_output=True, text=True, timeout=180)
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise EngineUnavailable(f"C++ 코어 빌드 실패: {exc}") from exc


def load_engine():
    """Load the in-process pybind11 module, building it when necessary."""
    global _module
    with _build_lock:
        if _module is not None:
            return _module
        suffix = sysconfig.get_config_var("EXT_SUFFIX") or ".so"
        candidates = [
            ROOT / "build" / ("ficc_pricing" + suffix),
            ROOT / "build" / "cmake" / ("ficc_pricing" + suffix),
        ]
        override = os.environ.get("FICC_PYTHON_MODULE")
        deployed = ROOT / "ficc" / "_native" / ("ficc_pricing" + suffix)
        if override:
            path = Path(override)
            if not path.is_file():
                raise EngineUnavailable(f"Python 바인딩을 찾을 수 없습니다: {path}")
        elif deployed.is_file() and (
            os.environ.get("CURSOR_APP_ID", "").strip()
            or os.environ.get("VERCEL", "").strip()
            or os.environ.get("FICC_VERIFY_DEPLOYMENT") == "1"
        ):
            # Deployment copies can change file timestamps; the build step
            # compiles this module for the exact runtime Python version.
            path = deployed
        elif os.environ.get("CURSOR_APP_ID", "").strip() or os.environ.get("VERCEL", "").strip():
            raise EngineUnavailable("배포된 서버에 C++ 가격평가 모듈이 없습니다. 빌드 설정을 확인하고 다시 게시하세요.")
        else:
            fresh = [p for p in candidates if not _stale(p)]
            if fresh:
                path = max(fresh, key=lambda p: p.stat().st_mtime)
            else:
                path = candidates[0]
                _build_binding(path)
        spec = importlib.util.spec_from_file_location("ficc_pricing", path)
        if spec is None or spec.loader is None:
            raise EngineUnavailable(f"Python 바인딩을 불러올 수 없습니다: {path}")
        module = importlib.util.module_from_spec(spec)
        try:
            spec.loader.exec_module(module)
        except (ImportError, OSError) as exc:
            raise EngineUnavailable(f"Python 바인딩을 불러올 수 없습니다: {exc}") from exc
        _module = module
        return module


def _build_binding(path: Path) -> None:
    try:
        import pybind11
    except ImportError as exc:
        raise EngineUnavailable("pybind11이 필요합니다. pip install -r requirements.txt를 실행하세요.") from exc
    names = [os.environ["CXX"]] if os.environ.get("CXX") else ["c++", "g++", "clang++"]
    compilers = list(dict.fromkeys(c for name in names if (c := shutil.which(name))))
    if not compilers:
        raise EngineUnavailable("C++17 컴파일러가 없습니다. CMake로 ir_pricing_engine을 빌드하세요.")
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + ".tmp")
    command = [
        compilers[0], "-std=c++17", "-O3", "-pthread", "-shared", "-fPIC",
        "-I" + str(CORE), "-I" + pybind11.get_include(),
        "-I" + sysconfig.get_paths()["include"],
        str(CORE / "bindings" / "python_api.cpp"), "-o", str(temporary),
    ]
    if platform.system() == "Darwin":
        command += ["-undefined", "dynamic_lookup"]
    for compiler in compilers:
        command[0] = compiler
        result = _run_build(command + ["-fopenmp"])
        if result.returncode and ("fopenmp" in result.stderr or "omp.h" in result.stderr or "-lomp" in result.stderr):
            result = _run_build(command)
        if result.returncode == 0:
            break
    if result.returncode:
        raise EngineUnavailable("C++ 코어 빌드 실패:\n" + result.stderr[-4000:])
    os.replace(temporary, path)


def calculate(payload: dict) -> dict:
    try:
        encoded = json.dumps(payload, ensure_ascii=False, allow_nan=False)
    except (TypeError, ValueError) as exc:
        raise InputError("입력에 유효하지 않은 숫자가 있습니다.") from exc

    # Bound memory and computation for unusually large requests.
    try:
        paths = float(payload.get("settings", {}).get("paths", 1000))
        maturities = [
            float(t.get("maturity", 0)) + (float(t.get("cms_tenor", 5)) if t.get("type") == "CMS" else 0)
            for t in payload.get("trades", [])
            if t.get("enabled", True)
        ]
        horizon = max(maturities, default=0)
        if paths * horizon > 100_000:
            raise InputError("경로 수 × 최대 만기(년)는 100,000 이하여야 합니다. 경로 수를 줄이세요.")
    except (AttributeError, TypeError, ValueError) as exc:
        if isinstance(exc, InputError):
            raise
        # Let the C++ core return the detailed validation error.
        pass

    cli = os.environ.get("FICC_CORE")
    engine = None if cli else load_engine()
    if not _run_slots.acquire(timeout=60):
        raise EngineUnavailable("계산 요청이 많습니다. 잠시 후 다시 시도하세요.")
    try:
        if cli:
            try:
                result = subprocess.run(
                    [cli], input=encoded, capture_output=True,
                    text=True, encoding="utf-8", timeout=60,
                )
            except subprocess.TimeoutExpired as exc:
                raise EngineUnavailable("계산 시간이 초과되었습니다. 거래 수 또는 시뮬레이션 경로 수를 줄이세요.") from exc
            except OSError as exc:
                raise EngineUnavailable(f"C++ 코어를 실행할 수 없습니다: {exc}") from exc
            try:
                output = json.loads(result.stdout)
            except json.JSONDecodeError as exc:
                raise EngineUnavailable("C++ 코어가 잘못된 응답을 반환했습니다. " + result.stderr[-1000:]) from exc
            if result.returncode == 2:
                raise InputError(output.get("error", "입력값이 잘못되었습니다."))
            if result.returncode:
                raise EngineUnavailable("C++ 코어 실행 중 오류가 발생했습니다.")
            output["binding"] = "cli"
            return output
        try:
            output = json.loads(engine.analyze_json(encoded))
        except ValueError as exc:
            raise InputError(str(exc)) from exc
        except MemoryError as exc:
            raise EngineUnavailable("계산에 필요한 메모리가 부족합니다.") from exc
        output["binding"] = "pybind11"
        return output
    finally:
        _run_slots.release()

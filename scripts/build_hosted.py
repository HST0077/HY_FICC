"""Build the C++ pricing module and apply database migrations before deployment."""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import sysconfig
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))


def run(command: list[str], env: dict | None = None) -> subprocess.CompletedProcess:
    return subprocess.run(command, cwd=ROOT, text=True, capture_output=True, timeout=600, env=env)


def build() -> Path:
    import pybind11

    core = ROOT / "ir_pricing_engine"
    suffix = sysconfig.get_config_var("EXT_SUFFIX") or ".so"
    output = ROOT / "ficc" / "_native" / ("ficc_pricing" + suffix)
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = output.with_name(output.name + ".tmp")

    base = [
        "-std=c++17", "-O3", "-pthread", "-shared", "-fPIC",
        "-I" + str(core), "-I" + pybind11.get_include(),
        "-I" + sysconfig.get_paths()["include"],
        str(core / "bindings" / "python_api.cpp"), "-o", str(temporary),
    ]
    if sys.platform.startswith("linux"):
        base.append("-Wl,-rpath,$ORIGIN")
    names = [os.environ["CXX"]] if os.environ.get("CXX") else ["g++", "c++", "clang++"]
    errors = []
    success = False
    for name in dict.fromkeys(names):
        compiler = shutil.which(name)
        if not compiler:
            continue
        result = run([compiler, *base, "-fopenmp"])
        if result.returncode and any(s in result.stderr for s in ("fopenmp", "omp.h", "-lomp", "-lgomp")):
            errors.append(result.stderr[-2000:])
            result = run([compiler, *base])
        if result.returncode == 0:
            success = True
        else:
            errors.append(result.stderr[-2000:])
        if success:
            break

    if not success and not any(shutil.which(n) for n in names):
        # Some Python build images have no system C++ compiler. Install one
        # only for this build; it is not included in the deployed application.
        import tempfile

        with tempfile.TemporaryDirectory(prefix="ficc-compiler-") as directory:
            installed = run([
                sys.executable, "-m", "pip", "install", "--disable-pip-version-check",
                "--target", directory, "ziglang==0.17.1",
            ])
            if installed.returncode:
                errors.append(installed.stderr[-2000:])
            else:
                env = dict(os.environ)
                env["PYTHONPATH"] = directory + os.pathsep + env.get("PYTHONPATH", "")
                env["ZIG_GLOBAL_CACHE_DIR"] = str(Path(directory) / "cache")
                result = run([sys.executable, "-m", "ziglang", "c++", *base], env=env)
                success = result.returncode == 0
                if not success:
                    errors.append(result.stderr[-4000:])

    if not success:
        raise RuntimeError("C++ pricing module build failed:\n" + "\n".join(errors[-3:]))
    os.replace(temporary, output)

    # Include C++ runtime libraries that may be absent from a minimal server.
    if sys.platform.startswith("linux") and shutil.which("ldd"):
        linked = run(["ldd", str(output)])
        for line in linked.stdout.splitlines():
            parts = line.strip().split()
            if len(parts) >= 3 and parts[1] == "=>" and parts[0] in (
                "libgomp.so.1", "libstdc++.so.6", "libgcc_s.so.1"
            ):
                library = Path(parts[2])
                if library.is_file():
                    shutil.copy2(library, output.parent / parts[0])

    # Verify that the compiled module actually loads before publishing it.
    env = dict(os.environ)
    env["FICC_VERIFY_DEPLOYMENT"] = "1"
    env.pop("FICC_CORE", None)
    env["FICC_PYTHON_MODULE"] = str(output)
    check = run([
        sys.executable, "-c",
        "from ficc.hedging.service import load_engine; "
        "from ficc.hedging.sample import sample_data; "
        "from ficc.hedging.service import calculate; "
        "d=sample_data(); d['trades']=d['trades'][:1]; d['settings']['risk']=False; "
        "r=calculate(d); assert r['binding']=='pybind11'; "
        "print('C++ pricing module ready:', load_engine().parallel)",
    ], env=env)
    if check.returncode:
        raise RuntimeError("C++ pricing module verification failed:\n" + check.stderr[-4000:])
    print(check.stdout.strip())
    return output


def main() -> None:
    build()
    if os.environ.get("DATABASE_URL", "").strip():
        from ficc.hedging import storage

        storage.migrate()
        print("Database migrations applied.")
    else:
        print("Database migrations skipped: DATABASE_URL is not set during this build.")


if __name__ == "__main__":
    main()

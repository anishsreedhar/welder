"""Stage a Windows package from a native (MSVC) Release build into a new, separate folder.

  python tools/windows/stage_package.py <build dir> <new package folder> [options]

The package gets the same layout as Build 003 and tools/package_windows.sh: bin\ (the executables,
every DLL they load, fonts, the ML worker, RIFE networks), python\, tools\, docs\, examples\,
models\, licenses\, color\aces\ and the launchers. It is staged only from:

  * the build folder (executables, fonts, manual), which must belong to this checkout;
  * files Git tracks in this checkout, as committed (no untracked notes, caches or local edits);
  * the DLLs the executables import, found by reading their import tables, from the SDK folders
    named in the build's CMakeCache.txt;
  * the newest complete x64 Visual C++ runtime on this machine (Visual Studio's redist or the
    installed Visual C++ Redistributable);
  * --carry: files no checkout holds (the ACES configs and the licences of the native SDKs), copied
    by name from a previous package and listed as carried in the manifest;
  * --python-from: an embedded Python made by bundle_pipeline_python.py (otherwise it downloads one).

The output folder must not exist: this never writes into the package Welder.bat runs. Afterwards
it writes <package>.manifest.json next to the folder (commit, SDK versions, flags, SHA-256 of every
file), runs check_build_deps.py --package, and starts the staged welder.exe with a PATH that has
only Windows' own folders, so a DLL left out of bin\ fails here and not on an artist's machine.
"""
import argparse
import datetime
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
SOURCE_ROOT = HERE.parent.parent

# Files no checkout holds, carried by name from a previous package (paths inside the package).
CARRY = [
    "color/aces/*.ocio",
    "licenses/FFmpeg-Windows-LGPL-3.0.txt",
    "licenses/imageio-dependencies/*.txt",
]
# Command-line FFmpeg tools Build 003 shipped beside the DLLs.
FFMPEG_TOOLS = ["ffmpeg.exe", "ffprobe.exe", "ffplay.exe"]
ML_FILES = ["strata_ml", "strata_ml_worker.py", "requirements.txt", "requirements-corridorkey.txt",
            "setup-ml.bat", "requirements-directml.txt"]
LAUNCHERS = ["try-it.bat", "Welder.bat", "Welder-reset-workspace.bat", "Welder-safe-mode.bat"]
X64 = 0x8664
# The Visual C++ runtime shipped beside the executables (Build 003's set), msvcp140.dll first.
VC_RUNTIME = ["msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "msvcp140_atomic_wait.dll",
              "msvcp140_codecvt_ids.dll", "vcruntime140.dll", "vcruntime140_1.dll", "vcruntime140_threads.dll",
              "concrt140.dll", "vccorlib140.dll", "vcomp140.dll"]


class StageError(Exception):
    pass


# ---------------------------------------------------------------- PE import tables

def pe_info(path):
    """(machine, [imported DLL names]) from a PE file's import and delay-import tables."""
    data = Path(path).read_bytes()
    if data[:2] != b"MZ":
        raise StageError(f"{path} is not a Windows executable")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise StageError(f"{path} has no PE header")
    machine, nsec = struct.unpack_from("<HH", data, pe + 4)
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    dirs = opt + (112 if magic == 0x20B else 96)
    sections = []
    for i in range(nsec):
        s = opt + opt_size + 40 * i
        vsize, va, rawsize, raw = struct.unpack_from("<IIII", data, s + 8)
        sections.append((va, max(vsize, rawsize), raw))

    def off(rva):
        for va, size, raw in sections:
            if va <= rva < va + size:
                return rva - va + raw
        return None

    def cstr(rva):
        o = off(rva)
        if o is None:
            return None
        end = data.index(b"\0", o)
        return data[o:end].decode("ascii", "replace")

    names = []
    for index, entry_size, name_at in ((1, 20, 12), (13, 32, 4)):  # imports, delay imports
        rva, size = struct.unpack_from("<II", data, dirs + 8 * index)
        o = off(rva) if rva else None
        while o is not None and o + entry_size <= len(data):
            entry = data[o:o + entry_size]
            if not any(entry):
                break
            name = cstr(struct.unpack_from("<I", entry, name_at)[0])
            if name:
                names.append(name)
            o += entry_size
    return machine, names


def system_dirs():
    root = Path(os.environ.get("SystemRoot", r"C:\Windows"))
    return [root / "System32", root]


def is_api_set(name):
    n = name.lower()
    return n.startswith("api-ms-win-") or n.startswith("ext-ms-")


def resolve_dlls(roots, search, provided, report):
    """Walk the imports of each root; return {dll name lower: Path} found in the search folders.
    A DLL found only in Windows' folders is the system's; one found nowhere is a problem."""
    found, system, missing, wrong_arch = {}, set(), {}, []
    provided = {k.lower() for k in provided}
    queue = [(Path(r), None) for r in roots]
    seen = set()
    while queue:
        path, parent = queue.pop()
        key = str(path).lower()
        if key in seen:
            continue
        seen.add(key)
        machine, imports = pe_info(path)
        if machine != X64:
            wrong_arch.append(str(path))
        for name in imports:
            low = name.lower()
            if low in found or low in system or low in provided or is_api_set(low):
                continue
            hit = next((d / name for d in search if (d / name).is_file()), None)
            if hit is not None and pe_info(hit)[0] != X64:
                wrong_arch.append(str(hit))
                hit = None
            if hit is not None:
                found[low] = hit
                queue.append((hit, path.name))
            elif any((d / name).is_file() for d in system_dirs()):
                system.add(low)
            else:
                missing.setdefault(name, path.name)
    for name, wanted_by in sorted(missing.items()):
        report["errors"].append(f"{name} (imported by {wanted_by}) is in none of: "
                                + "; ".join(str(d) for d in search))
    for p in wrong_arch:
        report["errors"].append(f"{p} is not an x64 binary")
    report["system_dlls"] = sorted(system)
    return found


# ---------------------------------------------------------------- build and source

def read_cache(path):
    cache = {}
    for line in Path(path).read_text(errors="replace").splitlines():
        m = re.match(r"^([A-Za-z0-9_.+-]+):[A-Z_]+=(.*)$", line)
        if m:
            cache[m.group(1)] = m.group(2)
    return cache


def unset(v):
    return not v or v.upper() in ("OFF", "FALSE", "NO", "0", "NOTFOUND") or v.endswith("-NOTFOUND")


def norm(p):
    return os.path.normcase(os.path.abspath(str(p)))


def load_module(name):
    spec = importlib.util.spec_from_file_location(name, HERE / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def git(source, *args):
    return subprocess.run(["git", "-C", str(source), *args], check=True, capture_output=True,
                          text=True).stdout


def tracked(source, *paths):
    """Files Git tracks under these paths, relative to the checkout."""
    out = git(source, "ls-files", "-z", "--", *paths)
    return [p for p in out.split("\0") if p]


class Blobs:
    """Tracked files as committed at HEAD: the same bytes whatever core.autocrlf or local edits say."""

    def __init__(self, source):
        self.proc = subprocess.Popen(["git", "-C", str(source), "cat-file", "--batch"],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def read(self, rel):
        self.proc.stdin.write(f"HEAD:{rel}\n".encode("utf-8"))
        self.proc.stdin.flush()
        header = self.proc.stdout.readline().decode("utf-8").split()
        if len(header) != 3:
            raise StageError(f"{rel} is not committed at HEAD")
        data = self.proc.stdout.read(int(header[2]))
        self.proc.stdout.read(1)
        return data

    def close(self):
        if self.proc.poll() is None:
            self.proc.stdin.close()
            self.proc.wait()


def welder_version(source):
    text = (source / "CMakeLists.txt").read_text(encoding="utf-8")
    version = re.search(r"project\(welder VERSION ([0-9.]+)", text).group(1)
    pre = re.search(r'set\(WELDER_PRERELEASE "([^"]*)"', text)
    build = re.search(r'set\(WELDER_PFX_BUILD "([^"]*)"', text)
    return version, (pre.group(1) if pre else ""), (build.group(1) if build else "")


def sdk_bins(cache, ocio_prefix):
    dirs = []
    if ocio_prefix:
        dirs.append(Path(ocio_prefix) / "bin")
    for key in ("STRATA_FFMPEG_DIR", "STRATA_OIIO_DIR", "STRATA_NCNN_DIR", "STRATA_OCIO_DIR"):
        v = cache.get(key, "")
        if not unset(v):
            dirs.append(Path(v) / "bin")
    prefix = cache.get("CMAKE_PREFIX_PATH", "")
    for p in prefix.split(";"):
        if p and not unset(p):
            dirs.append(Path(p) / "bin")
    out = []
    for d in dirs:
        if d.is_dir() and norm(d) not in (norm(x) for x in out):
            out.append(d)
    return out


def file_version(path):
    """The fixed file version of a Windows DLL, as a tuple (0,) when it has none."""
    import ctypes
    from ctypes import wintypes
    ver = ctypes.WinDLL("version")
    size = ver.GetFileVersionInfoSizeW(str(path), None)
    if not size:
        return (0,)
    buf = ctypes.create_string_buffer(size)
    if not ver.GetFileVersionInfoW(str(path), 0, size, buf):
        return (0,)
    ptr, length = ctypes.c_void_p(), wintypes.UINT()
    if not ver.VerQueryValueW(buf, "\\", ctypes.byref(ptr), ctypes.byref(length)):
        return (0,)
    ms, ls = struct.unpack_from("<II", ctypes.string_at(ptr.value, 16), 8)
    return (ms >> 16, ms & 0xFFFF, ls >> 16, ls & 0xFFFF)


def vc_runtime(explicit):
    """(DLL paths, version, where) of the newest complete x64 Visual C++ runtime on this machine:
    Visual Studio's redist folders, or the installed Visual C++ Redistributable in System32. DLLs
    in the package may have been built with a newer toolset than Welder, and those need a runtime
    at least as new as their own, so the newest wins."""
    candidates = []
    if explicit:
        crt = Path(explicit)
        if not crt.is_dir():
            raise StageError(f"--crt-dir {crt} does not exist")
        candidates.append((f"--crt-dir {crt}", [crt] + list(crt.parent.glob("Microsoft.VC*.OpenMP"))))
    else:
        vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                       "Microsoft Visual Studio", "Installer", "vswhere.exe")
        installs = []
        if vswhere.is_file():
            installs = subprocess.run([str(vswhere), "-all", "-products", "*", "-property", "installationPath"],
                                      capture_output=True, text=True).stdout.split("\n")
        for inst in (i.strip() for i in installs if i.strip()):
            for root in Path(inst, "VC", "Redist", "MSVC").glob("*"):
                x64 = root / "x64"
                dirs = list(x64.glob("Microsoft.VC*.CRT")) + list(x64.glob("Microsoft.VC*.OpenMP"))
                if dirs:
                    candidates.append((f"Visual Studio redist {root}", dirs))
        candidates.append(("installed Visual C++ Redistributable", [system_dirs()[0]]))
    best = None
    for where, dirs in candidates:
        files = []
        for name in VC_RUNTIME:
            hit = next((d / name for d in dirs if (d / name).is_file()), None)
            if hit is None or pe_info(hit)[0] != X64:
                break
            files.append(hit)
        else:
            version = file_version(files[0])
            if best is None or version > best[1]:
                best = (files, version, where)
    if best is None:
        raise StageError("no complete x64 Visual C++ runtime found; install the Visual C++ Redistributable "
                         "or Visual Studio 2022, or pass --crt-dir")
    files, version, where = best
    return files, ".".join(str(v) for v in version), where


# ---------------------------------------------------------------- staging

class Stager:
    def __init__(self, package):
        self.package = package
        self.origin = {}  # package path -> where it came from

    def copy(self, src, rel, origin):
        dest = self.package / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dest)
        self.origin[Path(rel).as_posix()] = origin

    def put(self, rel, data, origin):
        dest = self.package / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        self.origin[Path(rel).as_posix()] = origin

    def write(self, rel, text, origin, crlf=False):
        dest = self.package / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        text = text.replace("\r\n", "\n")
        if crlf:
            text = text.replace("\n", "\r\n")
        dest.write_bytes(text.encode("utf-8"))
        self.origin[Path(rel).as_posix()] = origin


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def find_outputs(build):
    for d in (build / "Release", build):
        if (d / "welder.exe").is_file() and (d / "welder_ui.exe").is_file():
            return d
    raise StageError(f"no Release welder.exe and welder_ui.exe in {build} or {build / 'Release'}; build first")


def stage(a):
    source = Path(a.source).resolve() if a.source else SOURCE_ROOT
    build = Path(a.build).resolve()
    package = Path(a.package).resolve()
    report = {"errors": [], "warnings": [], "notes": []}

    # Never into an existing folder: the live package stays as it is, and nothing stale survives.
    if package.exists():
        raise StageError(f"{package} already exists; stage into a new folder (this never overwrites a package)")
    if any(norm(package).startswith(norm(p) + os.sep) or norm(package) == norm(p)
           for p in (source / "dist",)):
        raise StageError(f"{package} is inside {source / 'dist'}, which Welder.bat runs; stage elsewhere")
    cache_path = build / "CMakeCache.txt"
    if not cache_path.is_file():
        raise StageError(f"no CMakeCache.txt in {build}")
    cache = read_cache(cache_path)
    home = cache.get("CMAKE_HOME_DIRECTORY", "")
    if norm(home) != norm(source):
        raise StageError(f"{build} was configured for {home}, not {source}")
    outputs = find_outputs(build)
    commit = git(source, "rev-parse", "HEAD").strip()
    dirty = git(source, "status", "--porcelain", "--untracked-files=no").strip()
    if dirty and not a.allow_dirty:
        raise StageError("the checkout has uncommitted changes to tracked files; commit them, or pass "
                         "--allow-dirty for a throwaway package:\n" + dirty)
    for exe in ("welder.exe", "welder_ui.exe"):
        if (outputs / exe).stat().st_mtime < (source / "CMakeLists.txt").stat().st_mtime:
            report["warnings"].append(f"{outputs / exe} is older than CMakeLists.txt; rebuild before staging")

    deps = load_module("check_build_deps")
    _, ocio_prefix, _, _ = deps.ocio_sdk(cache)
    sdks = sdk_bins(cache, ocio_prefix)
    runtime, runtime_version, runtime_where = vc_runtime(a.crt_dir)
    version, pre, pfx = welder_version(source)
    label = version + (f"-{pre}" if pre else "") + (f"-PFX.{pfx}" if pfx else "")
    title = f"Welder {version}" + (f"-{pre}" if pre else "") + (f" / PFX Build {pfx}" if pfx else "")

    carry_from = Path(a.carry).resolve() if a.carry else None
    if carry_from and not carry_from.is_dir():
        raise StageError(f"--carry {carry_from} does not exist")
    rife = Path(a.rife_models).resolve() if a.rife_models else source / "models" / "rife"

    bundler = load_module("bundle_pipeline_python")
    stamp = hashlib.sha256((HERE / "bundle_pipeline_python.py").read_bytes()
                           + bundler.REQUIREMENTS.read_bytes()).hexdigest()
    if a.python_from:
        donor = Path(a.python_from).resolve()
        marker = donor / bundler.MARKER
        if not marker.is_file() or marker.read_text(encoding="ascii").strip() != stamp:
            raise StageError(f"{donor} was not made by this checkout's bundle_pipeline_python.py "
                             "(its stamp differs); leave --python-from out to make a fresh one")

    package.mkdir(parents=True)
    blobs = Blobs(source)
    try:
        return fill(a, source, build, package, cache, outputs, commit, dirty, deps, sdks, runtime, runtime_version,
                    runtime_where, title, label, carry_from, rife, bundler, stamp, blobs, report)
    except BaseException:
        print(f"error: staging stopped partway; delete {package} before staging into it again", file=sys.stderr)
        raise
    finally:
        blobs.close()


def fill(a, source, build, package, cache, outputs, commit, dirty, deps, sdks, runtime, runtime_version,
         runtime_where, title, label, carry_from, rife, bundler, stamp, blobs, report):
    s = Stager(package)

    # bin\: the executables, every DLL they load, the C++ runtime.
    for exe in ("welder_ui.exe", "welder.exe"):
        s.copy(outputs / exe, f"bin/{exe}", "build")
    if not unset(cache.get("STRATA_FFMPEG_DIR", "")):
        ffmpeg_bin = Path(cache["STRATA_FFMPEG_DIR"]) / "bin"
        for tool in FFMPEG_TOOLS:
            if (ffmpeg_bin / tool).is_file():
                s.copy(ffmpeg_bin / tool, f"bin/{tool}", f"sdk:{ffmpeg_bin}")
    abc = cache.get("STRATA_ABCCONVERT", "")
    if (build / "alembic-tools" / "abcconvert.exe").is_file():
        for f in (build / "alembic-tools").rglob("*"):
            if f.is_file():
                s.copy(f, f"bin/alembic-tools/{f.relative_to(build / 'alembic-tools').as_posix()}", "build")
    elif not unset(abc):
        report["warnings"].append(f"STRATA_ABCCONVERT={abc} is set, but the build has no alembic-tools folder")
    for f in runtime:
        s.copy(f, f"bin/{f.name}", f"vc-runtime {runtime_version}:{f.parent}")
    report["notes"].append(f"Visual C++ runtime {runtime_version} from the {runtime_where}")
    roots = [package / rel for rel in list(s.origin) if rel.endswith(".exe")]
    search = [outputs] + sdks
    dlls = resolve_dlls(roots, search, VC_RUNTIME, report)
    for low, path in sorted(dlls.items()):
        rel = f"bin/{path.name}"
        if rel not in s.origin:
            s.copy(path, rel, f"sdk:{path.parent}" if path.parent != outputs else "build")
    report["notes"].append(f"{len(dlls)} DLLs imported, from: " + "; ".join(str(d) for d in search))

    for f in sorted((outputs / "fonts").glob("*")):
        s.copy(f, f"bin/fonts/{f.name}", "build")
    for rel in tracked(source, *[f"ml/{m}" for m in ML_FILES]):
        if "__pycache__" in rel:
            continue
        dest = "bin/ml/" + rel[len("ml/"):]
        if rel.endswith(".bat"):
            s.write(dest, blobs.read(rel).decode("utf-8"), "git", crlf=True)
        else:
            s.put(dest, blobs.read(rel), "git")
    if "STRATA_HAVE_NCNN" in deps.compiled_definitions(build):
        for m in deps.RIFE_MODELS:
            for f in ("flownet.param", "flownet.bin"):
                if not (rife / m / f).is_file():
                    raise StageError(f"RIFE is compiled in but {rife / m / f} is missing (--rife-models)")
        for f in sorted(rife.rglob("*")):
            if f.is_file():
                s.copy(f, f"bin/models/rife/{f.relative_to(rife).as_posix()}", f"rife:{rife}")

    # Files from the checkout: only what Git tracks.
    for rel in tracked(source, "docs"):
        s.put(rel, blobs.read(rel), "git")
    for rel in tracked(source, "licenses", "examples"):
        if rel.startswith("examples/") and not (rel.count("/") == 1 and rel.endswith(".weld")) \
                and not rel.startswith("examples/nk/") and not rel.startswith("examples/scripts/pipeline/"):
            continue
        s.put(rel, blobs.read(rel), "git")
    for name in ("README.md", "LICENSE", "THIRD_PARTY_NOTICES.md"):
        s.put(name, blobs.read(name), "git")
    for name in ("nk2strata.py", "nk_compare.py"):
        s.put(f"tools/{name}", blobs.read(f"tools/{name}"), "git")
    for rel in tracked(source, "tools/python"):
        if "__pycache__" not in rel:
            s.put(rel, blobs.read(rel), "git")
    for name in LAUNCHERS:
        s.write(name, blobs.read(f"tools/windows/{name}").decode("utf-8"), "git", crlf=True)
    repo = cache.get("WELDER_GITHUB_REPO", "") or "anishsreedhar/welder"
    readme = blobs.read("tools/windows/README-WINDOWS.txt").decode("utf-8")
    s.write("README-WINDOWS.txt", readme.replace("@VERSION@", label).replace("@REPO@", repo), "git", crlf=True)
    manual = next((p for p in (build / "Welder-Manual.html", outputs / "Welder-Manual.html") if p.is_file()), None)
    if manual is None:
        raise StageError(f"no Welder-Manual.html in {build}; build the welder_manual target")
    s.copy(manual, "Welder-Manual.html", "build")

    # Generated: the hand-installed models folders. (The example .nk's translation ships as committed.)
    before = set(p for p in package.rglob("*") if p.is_file())
    subprocess.run([sys.executable, str(source / "tools" / "make_model_folders.py"), str(package)], check=True)
    for p in package.rglob("*"):
        if p.is_file() and p not in before:
            s.origin[p.relative_to(package).as_posix()] = "generated"

    # Carried by name from a previous package.
    if carry_from:
        for pattern in CARRY:
            hits = [p for p in carry_from.glob(pattern) if p.is_file()]
            if not hits:
                report["errors"].append(f"--carry: nothing matches {pattern} in {carry_from}")
            for p in sorted(hits):
                rel = p.relative_to(carry_from).as_posix()
                if rel in s.origin:
                    continue
                s.copy(p, rel, f"carried:{carry_from}")
    else:
        report["warnings"].append("no --carry package: the ACES configs and native SDK licences are left out")

    # python\: the embedded runtime with requests and PySide6.
    if a.python_from:
        donor = Path(a.python_from).resolve()
        bundler.stage(package / "python", stamp, source=donor)
        py_origin = f"python:{donor}"
    else:
        bundler.stage(build / "python", stamp)
        bundler.stage(package / "python", stamp, source=build / "python")
        py_origin = "python:bundle_pipeline_python.py"
    for p in (package / "python").rglob("*"):
        if p.is_file():
            s.origin[p.relative_to(package).as_posix()] = py_origin
    py_version = subprocess.run([str(package / "python" / "python.exe"), "--version"], capture_output=True,
                                text=True).stdout.strip()

    # The dependency report and the build record.
    dep_json = package.parent / f"{package.name}.dependency-report.json"
    check = subprocess.run([sys.executable, str(HERE / "check_build_deps.py"), str(build), "--source", str(source),
                            "--package", str(package), "--json", str(dep_json)]
                           + (["--rife-models", str(rife)] if a.rife_models else []),
                           capture_output=True, text=True)
    print(check.stdout)
    dep = json.loads(dep_json.read_text(encoding="utf-8"))
    if check.returncode:
        report["errors"].append("check_build_deps.py --package failed (see above)")
    versions = {r["key"]: r["version"] for r in dep["rows"] if r.get("version")}
    ocio_v = versions.get("ocio", "")
    lines = [f"{title} | Windows x64", "",
             "Extract the full ZIP and run Welder.bat."]
    if ocio_v:
        lines.append(f"OpenColorIO {ocio_v} with built-in ACES and custom .ocio configurations.")
    lines.append(f"Source commit {commit}")
    if a.note:
        lines += ["", a.note]
    s.write("BUILD.txt", "\n".join(lines) + "\n", "generated", crlf=True)

    # Smoke: the staged CLI with only Windows' own folders on PATH.
    env = dict(os.environ, PATH=os.pathsep.join(str(d) for d in system_dirs()))
    run = subprocess.run([str(package / "bin" / "welder.exe"), "--version"], capture_output=True, text=True,
                         env=env, cwd=str(package))
    smoke = (run.stdout + run.stderr).strip()
    if run.returncode != 0 or title not in smoke:
        report["errors"].append(f"staged welder.exe --version gave exit {run.returncode}: {smoke or '(no output)'}"
                                f"; expected '{title}'")

    files = {}
    for p in sorted(package.rglob("*")):
        if p.is_file():
            rel = p.relative_to(package).as_posix()
            files[rel] = {"sha256": sha256(p), "size": p.stat().st_size, "from": s.origin.get(rel, "unknown")}
    unknown = [r for r, f in files.items() if f["from"] == "unknown" and not r.startswith("python/")]
    if unknown:
        report["warnings"].append(f"{len(unknown)} file(s) of unknown origin, e.g. {unknown[:3]}")
    manifest = {
        "title": title, "package_label": label, "package": str(package),
        "staged_at": datetime.datetime.now().astimezone().isoformat(timespec="seconds"),
        "source": str(source), "commit": commit, "dirty": bool(dirty),
        "build": str(build), "generator": cache.get("CMAKE_GENERATOR", ""),
        "cxx_flags": cache.get("CMAKE_CXX_FLAGS", ""), "linker_flags": cache.get("CMAKE_EXE_LINKER_FLAGS", ""),
        "dependency_versions": versions, "python": py_version, "vc_runtime": {"version": runtime_version, "from": runtime_where,
                       "files": [str(f) for f in runtime]},
        "system_dlls": report["system_dlls"], "smoke": smoke,
        "notes": report["notes"], "warnings": report["warnings"] + dep.get("warnings", []),
        "errors": report["errors"], "files": files,
    }
    manifest_path = package.parent / f"{package.name}.manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=1), encoding="utf-8")

    print(f"Staged {title} ({len(files)} files, {sum(f['size'] for f in files.values()) / 1e6:.0f} MB)")
    print(f"  package:  {package}")
    print(f"  manifest: {manifest_path}")
    print(f"  commit:   {commit}")
    print(f"  smoke:    {smoke}")
    for w in report["warnings"]:
        print(f"  warning: {w}")
    for e in report["errors"]:
        print(f"  PROBLEM: {e}")
    return 1 if report["errors"] else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("build", help="configured and built CMake folder (Release)")
    ap.add_argument("package", help="new folder to stage into; must not exist")
    ap.add_argument("--source", help="checkout the build belongs to (default: this one)")
    ap.add_argument("--carry", help="previous package to carry the ACES configs and SDK licences from")
    ap.add_argument("--python-from", help="embedded Python folder to reuse (made by bundle_pipeline_python.py)")
    ap.add_argument("--rife-models", help="folder holding rife-v4.26 and rife-v4.22-lite")
    ap.add_argument("--crt-dir", help="Microsoft.VC*.CRT folder (default: the newest x64 runtime found)")
    ap.add_argument("--note", help="extra paragraph for BUILD.txt")
    ap.add_argument("--allow-dirty", action="store_true", help="stage from a checkout with uncommitted changes")
    a = ap.parse_args()
    try:
        return stage(a)
    except (StageError, subprocess.CalledProcessError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())

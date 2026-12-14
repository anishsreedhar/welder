#!/usr/bin/env python3
"""Read-only check of a Windows build's dependencies before anyone packages it.

  python tools/windows/check_build_deps.py <build dir or CMakeCache.txt>
  python tools/windows/check_build_deps.py <build dir> --package <staged Welder folder>
  python tools/windows/check_build_deps.py <build dir> --json report.json
  python tools/windows/check_build_deps.py <build dir> --rife-models <folder with both RIFE models>

Reads a configured CMake build (it never configures, builds, copies or deletes anything) and
reports, for each capability Welder for Windows ships with:

  * where its SDK comes from, and the version found there;
  * whether the build actually compiles the feature in (the STRATA_HAVE_* definitions in the
    generated Visual Studio projects or build.ninja), as opposed to files merely being on disk;
  * SDKs that live inside another Git checkout or worktree, or inside a build folder, where a
    cleanup or a removed worktree would silently break the next rebuild;
  * with --package, whether a staged package carries the matching runtime files.

Exit status: 0 when every required capability is present, 1 when one is missing or the cache
belongs to a different source tree, 2 for a usage error. Warnings alone don't fail unless
--strict is given. Nothing here contains a machine-specific path: every location comes from the
build being checked.
"""
import argparse
import json
import os
import re
import sys
from pathlib import Path

SOURCE_ROOT = Path(__file__).resolve().parents[2]

# Release builds of PFX Build 003 ship these. "required" fails the check when absent.
CAPABILITIES = [
    # key, label, required, compiled-in definition
    ("ocio", "OpenColorIO (colour management, custom .ocio)", True, "STRATA_HAVE_OCIO"),
    ("ffmpeg", "FFmpeg (movie read/write)", True, "STRATA_HAVE_FFMPEG"),
    ("audio", "FFmpeg swresample (movie audio)", True, "STRATA_HAVE_SWRESAMPLE"),
    ("oiio", "OpenImageIO (extra image formats, Cineon)", True, "STRATA_HAVE_OIIO"),
    ("ncnn", "ncnn/Vulkan (RIFE retime)", True, "STRATA_HAVE_NCNN"),
    ("gpu", "Vulkan GPU compute shaders", True, "STRATA_HAVE_GPU"),
    ("alembic", "Native Alembic", True, "STRATA_HAVE_ALEMBIC"),
    ("abcconvert", "abcconvert (legacy HDF5 Alembic)", False, None),
    ("openusd", "Native OpenUSD (off in Build 003; Blender handles USD)", False, "STRATA_HAVE_OPENUSD"),
    ("assimp", "Assimp glTF (off in Build 003; Blender handles glTF)", False, "STRATA_HAVE_ASSIMP"),
    ("rife_models", "RIFE models rife-v4.26 and rife-v4.22-lite", True, None),
]
RIFE_MODELS = ("rife-v4.26", "rife-v4.22-lite")


class Report:
    def __init__(self):
        self.rows = []
        self.errors = []
        self.warnings = []
        self.notes = []

    def row(self, key, label, required, status, source="", version="", compiled=None, detail=""):
        self.rows.append(dict(key=key, label=label, required=required, status=status, source=source,
                              version=version, compiled=compiled, detail=detail))
        if status != "ok" and required:
            self.errors.append(f"{label}: {detail or status}")


def read_cache(path):
    cache = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith(("#", "//")):
                continue
            m = re.match(r"^([^:=]+)(?::[A-Z]+)?=(.*)$", line)
            if m:
                cache[m.group(1)] = m.group(2)
    return cache


def unset(value):
    return not value or value.upper().endswith("NOTFOUND") or value.upper() in ("OFF", "FALSE", "0", "NO")


def is_on(value):
    return (value or "").upper() in ("ON", "TRUE", "1", "YES")


def norm(p):
    return os.path.normcase(os.path.abspath(p))


def inside(child, parent):
    try:
        return os.path.commonpath([norm(child), norm(parent)]) == norm(parent)
    except ValueError:  # different drives
        return False


def git_checkout_of(path):
    """The folder holding .git (a repository or a worktree) that contains path, if any."""
    p = Path(path)
    for d in [p, *p.parents]:
        if (d / ".git").exists():
            return d
    return None


def compiled_definitions(build_dir):
    found = set()
    pat = re.compile(r"STRATA_HAVE_[A-Z0-9_]+")
    for name in os.listdir(build_dir):
        if name.endswith(".vcxproj") or name == "build.ninja":
            with open(os.path.join(build_dir, name), encoding="utf-8", errors="replace") as f:
                found.update(pat.findall(f.read()))
    return found


def header_define(path, names):
    try:
        text = Path(path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None
    parts = []
    for n in names:
        m = re.search(rf"#define\s+{n}\s+(\d+)", text)
        if not m:
            return None
        parts.append(m.group(1))
    return ".".join(parts)


def cmake_package_version(path):
    try:
        m = re.search(r'set\(PACKAGE_VERSION\s+"([^"]+)"\)', Path(path).read_text(errors="replace"))
    except OSError:
        return None
    return m.group(1) if m else None


def ocio_sdk(cache):
    """(source description, prefix holding include/ and bin/, version, problem)."""
    cfg_dir = cache.get("OpenColorIO_DIR", "")
    if not unset(cfg_dir):
        version = cmake_package_version(Path(cfg_dir) / "OpenColorIOConfigVersion.cmake")
        prefix = None
        targets = Path(cfg_dir) / "OpenColorIOTargets.cmake"
        if targets.exists():
            m = re.search(r'set\(_IMPORT_PREFIX\s+"([^"]+)"\)', targets.read_text(errors="replace"))
            prefix = m.group(1) if m else None
        if not Path(cfg_dir).is_dir():
            return f"OpenColorIO_DIR={cfg_dir}", prefix, version, "OpenColorIO_DIR no longer exists"
        if not prefix:
            # A standard CMake export computes its prefix from its own location: the config sits in
            # <prefix>/lib/cmake/OpenColorIO or (vcpkg) <prefix>/share/opencolorio.
            for up in (Path(cfg_dir).parent.parent, Path(cfg_dir).parent.parent.parent):
                if any(Path(up, "bin").glob("OpenColorIO*.dll")):
                    prefix = str(up)
                    break
        return f"OpenColorIO_DIR={cfg_dir}", prefix, version, None
    static = cache.get("STRATA_OCIO_DIR", "")
    if not unset(static):
        version = cmake_package_version(Path(static) / "lib/cmake/OpenColorIO/OpenColorIOConfigVersion.cmake")
        problem = None if Path(static, "include").is_dir() else "STRATA_OCIO_DIR has no include folder"
        return f"STRATA_OCIO_DIR={static}", static, version, problem
    return "", None, None, "neither OpenColorIO_DIR nor STRATA_OCIO_DIR is set"


def check(cache, build_dir, source_dir, rife_dir, report):
    defs = compiled_definitions(build_dir)
    report.notes.append(f"Generator: {cache.get('CMAKE_GENERATOR', '?')}")
    report.notes.append(f"Compiled-in features: {', '.join(sorted(defs)) or 'none found'}")
    if "Visual Studio" in cache.get("CMAKE_GENERATOR", "") or "cl.exe" in cache.get("CMAKE_CXX_COMPILER", "").lower():
        flags = cache.get("CMAKE_CXX_FLAGS", "")
        missing = [f for f in ("/D_USE_MATH_DEFINES", "/utf-8") if f.lower() not in flags.lower()]
        if missing:
            report.warnings.append(f"CMAKE_CXX_FLAGS lacks {' and '.join(missing)}: the sources need them with MSVC, so "
                                   "this build compiles only if they come from elsewhere (e.g. a CL environment "
                                   "variable), and a fresh configure fails")
    pfx = cache.get("WELDER_PFX_BUILD")
    if pfx:
        report.notes.append(f"WELDER_PFX_BUILD={pfx}")
    locations = {}  # key -> folder the dependency lives in, for the checkout check

    def done(key, label, required, ok_files, source, version, define, detail_missing, location=None):
        compiled = (define in defs) if define else None
        if ok_files and (compiled is None or compiled):
            status, detail = "ok", ""
        elif ok_files and compiled is False:
            status, detail = "not compiled", f"configured, but the build does not define {define} (not compiled in)"
        else:
            status, detail = "missing", detail_missing
        report.row(key, label, required, status, source, version or "", compiled, detail)
        if location:
            locations[key] = location

    # OpenColorIO
    src, prefix, version, problem = ocio_sdk(cache)
    dll_ok = bool(prefix) and any(Path(prefix, "bin").glob("OpenColorIO*.dll"))
    if src.startswith("STRATA_OCIO_DIR"):
        dll_ok = True  # static build: nothing to stage
    done("ocio", CAPABILITIES[0][1], True, problem is None and dll_ok, src, version, "STRATA_HAVE_OCIO",
         problem or "the OCIO SDK's runtime DLL was not found", prefix)
    if not unset(cache.get("OpenColorIO_DIR", "")):
        locations["ocio-config"] = cache["OpenColorIO_DIR"]

    # FFmpeg + audio
    ff = cache.get("STRATA_FFMPEG_DIR", "")
    ff_ok = not unset(ff) and Path(ff, "include", "libavcodec").is_dir()
    ff_ver = None
    if ff_ok:
        inc = Path(ff, "include")
        codec = (header_define(inc / "libavcodec/version_major.h", ["LIBAVCODEC_VERSION_MAJOR"])
                 or header_define(inc / "libavcodec/version.h", ["LIBAVCODEC_VERSION_MAJOR"]))  # FFmpeg < 6
        minor = header_define(inc / "libavcodec/version.h", ["LIBAVCODEC_VERSION_MINOR"])
        ff_ver = f"libavcodec {codec}.{minor}" if codec and minor else None
    done("ffmpeg", CAPABILITIES[1][1], True, ff_ok, f"STRATA_FFMPEG_DIR={ff}" if ff else "", ff_ver,
         "STRATA_HAVE_FFMPEG", "STRATA_FFMPEG_DIR is unset or has no include/libavcodec", ff if ff_ok else None)
    sw_ok = ff_ok and any(Path(ff, "lib").glob("*swresample*"))
    done("audio", CAPABILITIES[2][1], True, sw_ok, f"STRATA_FFMPEG_DIR={ff}" if ff else "", "",
         "STRATA_HAVE_SWRESAMPLE", "no libswresample in the FFmpeg SDK: movies would have no audio")

    # OpenImageIO
    oi = cache.get("STRATA_OIIO_DIR", "")
    oi_ok = not unset(oi) and Path(oi, "include", "OpenImageIO").is_dir()
    oi_ver = header_define(Path(oi, "include/OpenImageIO/oiioversion.h"),
                           ["OIIO_VERSION_MAJOR", "OIIO_VERSION_MINOR", "OIIO_VERSION_PATCH"]) if oi_ok else None
    done("oiio", CAPABILITIES[3][1], True, oi_ok, f"STRATA_OIIO_DIR={oi}" if oi else "", oi_ver,
         "STRATA_HAVE_OIIO", "STRATA_OIIO_DIR is unset or has no include/OpenImageIO", oi if oi_ok else None)

    # ncnn
    nc = cache.get("STRATA_NCNN_DIR", "")
    nc_cfg = None
    if not unset(nc):
        for rel in ("lib/cmake/ncnn", "share/ncnn"):
            if Path(nc, rel, "ncnnConfig.cmake").exists():
                nc_cfg = Path(nc, rel)
    done("ncnn", CAPABILITIES[4][1], True, nc_cfg is not None, f"STRATA_NCNN_DIR={nc}" if nc else "",
         cmake_package_version(nc_cfg / "ncnnConfigVersion.cmake") if nc_cfg else None, "STRATA_HAVE_NCNN",
         "STRATA_NCNN_DIR is unset or has no ncnnConfig.cmake", nc if nc_cfg else None)

    # GPU shaders
    glslang = cache.get("GLSLANG_VALIDATOR", "")
    gpu_on = is_on(cache.get("STRATA_GPU", "ON"))
    gl_ok = gpu_on and not unset(glslang) and Path(glslang).exists()
    done("gpu", CAPABILITIES[5][1], True, gl_ok, f"GLSLANG_VALIDATOR={glslang}" if glslang else "", "",
         "STRATA_HAVE_GPU", "STRATA_GPU is off" if not gpu_on else "glslangValidator was not found",
         str(Path(glslang).parent) if gl_ok else None)
    if gl_ok and not inside(glslang, source_dir):
        report.warnings.append(f"glslangValidator comes from {glslang}; the GPU shaders depend on that "
                               "installation being present when the build is reconfigured")

    # Alembic (bundled source) and abcconvert (optional tool)
    done("alembic", CAPABILITIES[6][1], True, is_on(cache.get("STRATA_ALEMBIC", "ON")), "third_party/alembic",
         "", "STRATA_HAVE_ALEMBIC", "STRATA_ALEMBIC is off")
    abc = cache.get("STRATA_ABCCONVERT", "")
    done("abcconvert", CAPABILITIES[7][1], False, not unset(abc) and Path(abc).exists(),
         f"STRATA_ABCCONVERT={abc}" if abc else "", "", None,
         "not found: legacy HDF5 Alembic files cannot be converted")

    # Optional geometry SDKs: report what the build chose, never fail on them.
    for key, label, _, define in CAPABILITIES[8:10]:
        opt = "STRATA_OPENUSD" if key == "openusd" else "STRATA_ASSIMP"
        on = is_on(cache.get(opt, "OFF"))
        compiled = define in defs
        status = "ok" if on and compiled else ("off" if not on else "not compiled")
        report.row(key, label, False, status, f"{opt}={cache.get(opt, 'OFF')}", "", compiled,
                   "" if status != "not compiled" else f"{opt} is ON but {define} is not defined")

    # RIFE models in the source tree (packaging copies them from here)
    missing = [f"{m}/{f}" for m in RIFE_MODELS for f in ("flownet.param", "flownet.bin")
               if not Path(rife_dir, m, f).exists()]
    report.row("rife_models", CAPABILITIES[10][1], True, "ok" if not missing else "missing",
               str(rife_dir), "", None,
               "" if not missing else "missing " + ", ".join(missing) + " (run tools/fetch_rife_models.sh)")

    # Dependencies that live in another checkout or a build folder
    for key, loc in locations.items():
        owner = git_checkout_of(loc)
        if owner and norm(owner) != norm(source_dir):
            report.warnings.append(f"{key}: {loc} is inside another Git checkout ({owner}); removing or "
                                   "cleaning that checkout breaks this build")
        elif owner and inside(loc, Path(source_dir, "build")):
            report.warnings.append(f"{key}: {loc} is inside this checkout's build folder; a clean wipes it")
        elif re.search(r"[\\/]build[\\/]", str(loc), re.I) or re.search(r"[\\/]cmake-build", str(loc), re.I):
            report.warnings.append(f"{key}: {loc} looks like another project's build output, not an "
                                   "installed SDK; a rebuild of that project can change it")
    return defs


def check_package(pkg, defs, report):
    pkg = Path(pkg)
    bin_ = pkg / "bin"
    expect = [
        ("welder_ui.exe", ["welder_ui.exe"], True),
        ("welder.exe", ["welder.exe"], True),
        ("OpenColorIO DLL", ["OpenColorIO*.dll"], "STRATA_HAVE_OCIO" in defs),
        ("FFmpeg avcodec DLL", ["avcodec-*.dll"], "STRATA_HAVE_FFMPEG" in defs),
        ("FFmpeg swresample DLL", ["swresample-*.dll"], "STRATA_HAVE_SWRESAMPLE" in defs),
        ("OpenImageIO DLL", ["OpenImageIO.dll"], "STRATA_HAVE_OIIO" in defs),
        ("ncnn DLL", ["ncnn.dll"], "STRATA_HAVE_NCNN" in defs),
    ]
    for label, globs, needed in expect:
        if not needed:
            continue
        if not any(any(bin_.glob(g)) for g in globs):
            report.errors.append(f"package: {label} missing from {bin_}")
    for m in RIFE_MODELS:
        for f in ("flownet.param", "flownet.bin"):
            if not (bin_ / "models" / "rife" / m / f).exists():
                report.errors.append(f"package: bin/models/rife/{m}/{f} missing")
    aces = list((pkg / "color" / "aces").glob("*.ocio"))
    if len(aces) < 8:
        report.errors.append(f"package: {len(aces)} ACES configs in color/aces (Build 003 ships 8)")
    py = pkg / "python" / "python.exe"
    if not py.exists():
        report.errors.append("package: python/python.exe missing (embedded Python, PySide6, .nk import)")
    report.notes.append(f"Package checked: {pkg} ({len(aces)} ACES configs)")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("build", help="configured CMake build folder, or its CMakeCache.txt")
    ap.add_argument("--source", help="source tree the build must belong to (default: this checkout)")
    ap.add_argument("--rife-models", help="folder holding rife-v4.26 and rife-v4.22-lite "
                    "(default: <source>/models/rife, which Git ignores)")
    ap.add_argument("--package", help="staged Welder folder to check for matching runtime files")
    ap.add_argument("--json", help="also write the report as JSON to this file")
    ap.add_argument("--strict", action="store_true", help="fail on warnings too")
    a = ap.parse_args()

    cache_path = Path(a.build)
    if cache_path.is_dir():
        cache_path = cache_path / "CMakeCache.txt"
    if not cache_path.is_file():
        print(f"error: no CMakeCache.txt at {cache_path}", file=sys.stderr)
        return 2
    build_dir = cache_path.parent
    source_dir = Path(a.source).resolve() if a.source else SOURCE_ROOT
    cache = read_cache(cache_path)
    report = Report()

    home = cache.get("CMAKE_HOME_DIRECTORY", "")
    if home and norm(home) != norm(source_dir):
        report.errors.append(f"this cache was configured for {home}, not {source_dir}; never reuse it "
                             "for another checkout (configure a fresh build folder instead)")
    rife_dir = Path(a.rife_models) if a.rife_models else source_dir / "models" / "rife"
    defs = check(cache, build_dir, source_dir, rife_dir, report)
    if a.package:
        if not Path(a.package).is_dir():
            print(f"error: no package folder at {a.package}", file=sys.stderr)
            return 2
        check_package(a.package, defs, report)

    print(f"Build:  {build_dir}")
    print(f"Source: {source_dir}")
    for n in report.notes:
        print(f"  {n}")
    print()
    for r in report.rows:
        mark = {"ok": "ok  ", "off": "off ", "missing": "MISS", "not compiled": "NOT "}.get(r["status"], "??  ")
        req = "required" if r["required"] else "optional"
        ver = f" [{r['version']}]" if r["version"] else ""
        print(f"[{mark}] {r['label']} ({req}){ver}")
        if r["source"]:
            print(f"         from {r['source']}")
        if r["detail"]:
            print(f"         {r['detail']}")
    if report.warnings:
        print("\nWarnings:")
        for w in report.warnings:
            print(f"  - {w}")
    if report.errors:
        print("\nProblems:")
        for e in report.errors:
            print(f"  - {e}")

    failed = bool(report.errors) or (a.strict and bool(report.warnings))
    print("\nResult: " + ("FAIL" if failed else "PASS") +
          f" ({len(report.errors)} problem(s), {len(report.warnings)} warning(s))")
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            json.dump(dict(build=str(build_dir), source=str(source_dir), notes=report.notes, rows=report.rows,
                           warnings=report.warnings, errors=report.errors, passed=not failed), f, indent=2)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

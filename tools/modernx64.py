"""The clang-built exe for 64-bit Windows (#4835): `modern.py --link --x64`.

It's the IDE's Normal x64 (ide/vs2025's Normal|x64, read by tools/project.py) compiled by clang and linked by lld-link,
with the renderer choice of the 32-bit clang exe (modernrender.py: D3D9, OpenGL, Vulkan):

- **What's compiled, and how**: the Normal|x64 units of every project of ide/vs2025 (the game, RenderWare, zlib,
  libpng, libjpeg, libogg, libvorbis; port/linux/audio's OpenAL Soft DirectSound and FFmpeg user tracks), each with
  its project's defines, include folders, forced include, /J and CompileAs, as clang's flags. The system headers are
  the IncludePath MSBuild gives that configuration: Visual Studio's MSVC include folder and the Windows SDK's ucrt, um
  and shared, then the project's own additions (DirectX 9.0b's SDK headers for D3DX's, the Platform SDK's). GTA_FIXES
  is the project's, kept only with --fixes, as for the 32-bit link. The C++ files are C++14 with exceptions and RTTI,
  MSVC's defaults (the 32-bit link's VC7 LIBCMT limits aren't needed with a modern CRT).
- **The C runtime is MSVC's**, static (the project's RuntimeLibrary MultiThreaded: libcmt, libcpmt, libvcruntime and
  the UCRT's libucrt), and the import libraries are the Windows SDK's, both x64. VC7's LIBCMT has no x64 build.
- **The libraries** are the project's Link AdditionalDependencies from its AdditionalLibraryDirectories (D3DX's
  Microsoft.DXSDK.D3DX package, OpenAL Soft's and FFmpeg's win64 import libraries, all in deps/), the SDK's for the
  rest (d3d9, dinput8, dxguid, strmiids, winmm, ws2_32 and MSBuild's default set), and DELAYLOAD as the project's
  (d3d9.dll, dinput8.dll). There's no ddraw.lib: x64 takes DirectDrawCreateEx from DDRAW.DLL at run time (#4900).
  The DLLs the project copies next to its exe (CopyFileToFolders: D3DX9_43.dll, OpenAL32.dll, FFmpeg's) are copied
  next to this one.
- **The resources** are the 32-bit clang exe's (build.compile_resources(nonmatching=True): VC7's rc.exe, the device
  selection dialog with the renderer list); a .res has no machine.

Where MSVC and the SDK are: --msvc (or GTASA_MSVC) is the MSVC toolset folder (`VC\\Tools\\MSVC\\<version>`, with
include and lib\\x64), --winsdk (or GTASA_WINSDK) the Windows SDK's (`Windows Kits\\10`, with Include\\<version> and
Lib\\<version>; the newest version with x64 libraries is taken, or the one --winsdk-version names). On Windows they
are found as MSBuild finds them when not given: a Developer Command Prompt's VCToolsInstallDir, WindowsSdkDir and
WindowsSDKVersion, else vswhere's newest Visual Studio with the x64 compiler and the SDK's registry key. Elsewhere
they must be given: a copy of those two folders (only include, lib\\x64, the SDK's Include\\<version>\\{ucrt,um,shared}
and Lib\\<version>\\{ucrt,um}\\x64 are read). Their headers' names are matched without case through modern.py's VFS
overlay, and their libraries through a folder of lower-case links (lld-link looks for kernel32.lib, the SDK has
kernel32.Lib).

It writes build/modern-x64-link/gta_sa.exe (build/modern-x64-opt/ with --opt, -fixes added with --fixes), its PDB,
map, link.rsp, link.log and symbols file (linksymbols.py), and report.tsv with each file's result.
"""
import collections
import concurrent.futures
import glob
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build  # noqa: E402
import linksymbols  # noqa: E402
import modernrender  # noqa: E402
import project  # noqa: E402
import vc7  # noqa: E402

ROOT = vc7.ROOT
CONFIGURATION = ("Normal", "x64")
TARGET = "--target=x86_64-pc-windows-msvc"
# modern.py's FLAGS without its target, defines and include rules: what makes clang read MSVC's code as cl does
FLAGS = ["-fms-extensions", "-fms-compatibility", "-fms-compatibility-version=19.40", "-nostdlibinc",
         "-Wno-nonportable-include-path", "-Wno-error=c++11-narrowing", "-fno-strict-aliasing",
         "-fdiagnostics-format=msvc", "-fno-caret-diagnostics", "-fno-color-diagnostics",
         # modern.py --link's: osw.cpp's renderer choice calls modernrender.py's dispatcher
         "-DGTASA_RENDER_SETS",
         # MSVC's STL asks for a clang at least as new as the one Visual Studio ships (clang 22 for MSVC 14.5x): the
         # devenv's clang 21 reads it as well for this code
         "-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"]
# C++14, MSVC's default, with its exceptions (/EHsc) and RTTI. -fno-strict-return as modern.py's CPP_FLAGS
CPP_FLAGS = ["-xc++", "-std=c++14", "-fexceptions", "-fcxx-exceptions", "-fno-strict-return"]
C_FLAGS = ["-xc", "-Wno-error=incompatible-pointer-types"]
DEBUG_INFO = ["-g", "-gcodeview"]
# the static C runtime (RuntimeLibrary MultiThreaded: what cl's objects name with /DEFAULTLIB, given here as the
# objects' directives are read only once a member of the library comes in) and MSBuild's CoreLibraryDependencies (but
# odbc's), which a project's AdditionalDependencies add to
DEFAULT_LIBRARIES = ["libcmt.lib", "libcpmt.lib", "libvcruntime.lib", "libucrt.lib", "oldnames.lib", "kernel32.lib", "user32.lib", "gdi32.lib", "winspool.lib", "comdlg32.lib", "advapi32.lib",
                     "shell32.lib", "ole32.lib", "oleaut32.lib", "uuid.lib"]
LINK_FLAGS = ["/NOLOGO", "/MACHINE:X64", "/SUBSYSTEM:WINDOWS", "/INCREMENTAL:NO", "/OPT:REF", "/ERRORLIMIT:0",
              "/DEMANGLE:NO", "delayimp.lib"]
DIAGNOSTIC = re.compile(r"^(.*?)\((\d+)(?:,\d+)?\)\s*: (warning|error|fatal error): (.*)$")


def path_of(text):
    """A path of the project's (backslashes, as Visual Studio writes them) on this host."""
    return os.path.normpath(text.replace("\\", os.sep) if os.sep != "\\" else text)


# ---- MSVC and the Windows SDK ----

def vswhere_msvc():
    """The newest Visual Studio's default MSVC toolset folder with the x64 compiler, by vswhere, or None."""
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio",
                           "Installer", "vswhere.exe")
    if not os.path.isfile(vswhere):
        return None
    result = subprocess.run([vswhere, "-latest", "-products", "*", "-requires",
                             "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                            capture_output=True, text=True, errors="replace")
    for install in result.stdout.splitlines():
        version_file = os.path.join(install.strip(), "VC", "Auxiliary", "Build",
                                    "Microsoft.VCToolsVersion.default.txt")
        if os.path.isfile(version_file):
            with open(version_file) as f:
                folder = os.path.join(install.strip(), "VC", "Tools", "MSVC", f.read().strip())
            if os.path.isdir(folder):
                return folder
    return None


def registry_winsdk():
    """The Windows 10/11 SDK's folder from its registry key, or None."""
    try:
        import winreg
    except ImportError:
        return None
    for view in (winreg.KEY_WOW64_32KEY, winreg.KEY_WOW64_64KEY):
        try:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Windows Kits\Installed Roots", 0,
                                winreg.KEY_READ | view) as key:
                return winreg.QueryValueEx(key, "KitsRoot10")[0]
        except OSError:
            pass
    return None


def find_msvc(given):
    folder = given or os.environ.get("GTASA_MSVC") or os.environ.get("VCToolsInstallDir")
    if not folder and vc7.WINDOWS:
        folder = vswhere_msvc()
    if not folder:
        sys.exit("--link --x64 needs MSVC's x64 C runtime: give --msvc (or GTASA_MSVC), Visual Studio's "
                 "VC\\Tools\\MSVC\\<version> folder, or a copy of its include and lib\\x64")
    folder = os.path.abspath(folder)
    if not os.path.isfile(os.path.join(folder, "lib", "x64", "libcmt.lib")):
        sys.exit(f"--msvc: {folder} has no lib/x64/libcmt.lib (MSVC's x64 libraries)")
    return folder


def find_winsdk(given, version):
    folder = given or os.environ.get("GTASA_WINSDK") or os.environ.get("WindowsSdkDir")
    if not folder and vc7.WINDOWS:
        folder = registry_winsdk()
    if not folder:
        sys.exit("--link --x64 needs the Windows SDK's x64 import libraries: give --winsdk (or GTASA_WINSDK), the "
                 "Windows Kits\\10 folder, or a copy of its Include\\<version> and Lib\\<version>")
    folder = os.path.abspath(folder)
    version = version or os.environ.get("GTASA_WINSDK_VERSION") or os.environ.get("WindowsSDKVersion", "")
    version = version.strip("\\/")
    if not version:
        found = [os.path.basename(os.path.dirname(os.path.dirname(path)))
                 for path in glob.glob(os.path.join(folder, "Lib", "*", "um", "x64"))]
        found = [name for name in found if os.path.isdir(os.path.join(folder, "Include", name, "um"))]
        if not found:
            sys.exit(f"--winsdk: {folder} has no Lib/<version>/um/x64 with its Include/<version>")
        version = max(found, key=lambda name: [int(part) if part.isdigit() else 0 for part in name.split(".")])
    for part in (("Include", version, "um"), ("Include", version, "ucrt"), ("Lib", version, "um", "x64"),
                 ("Lib", version, "ucrt", "x64")):
        if not os.path.isdir(os.path.join(folder, *part)):
            sys.exit(f"--winsdk: {folder} has no {'/'.join(part)}")
    return folder, version


class Toolset:
    """MSVC's and the SDK's folders: the include folders MSBuild's IncludePath has and the x64 library folders."""

    def __init__(self, msvc, winsdk, version):
        self.msvc, self.winsdk, self.version = msvc, winsdk, version
        include = os.path.join(winsdk, "Include", version)
        self.includes = [os.path.join(msvc, "include")] + [os.path.join(include, name) for name in
                                                              ("ucrt", "um", "shared")]
        lib = os.path.join(winsdk, "Lib", version)
        self.libraries = [os.path.join(msvc, "lib", "x64"), os.path.join(lib, "ucrt", "x64"),
                          os.path.join(lib, "um", "x64")]

    def describe(self):
        return f"MSVC {os.path.basename(self.msvc)} ({self.msvc}), Windows SDK {self.version} ({self.winsdk})"


# ---- compiling ----

def settings_flags(settings, fixes):
    """A unit's project settings as clang's flags: (flags, cpp)."""
    flags = []
    for define in project.split_list(settings.get("PreprocessorDefinitions", "")):
        if define == "GTA_FIXES" and not fixes:
            continue
        flags.append("-D" + define)
    if fixes:
        flags.append("-DGTA_FIXES")
    options = settings.get("AdditionalOptions", "").split()
    if "/J" in options:
        flags.append("-funsigned-char")
    for folder in project.split_list(settings.get("AdditionalIncludeDirectories", "")):
        flags.append("-I" + path_of(folder))
    for forced in project.split_list(settings.get("ForcedIncludeFiles", "")):
        flags += ["-include", path_of(forced)]
    return flags


def resource_includes(clang):
    """clang's own headers (its intrinsics': emmintrin.h...), which clang-cl reads ahead of MSVC's, as MSVC's declare the
    intrinsics as functions that only cl has bodies for (libvorbis' _mm_cvtsd_si32 was undefined at the link)."""
    result = subprocess.run([clang, "-print-resource-dir"], capture_output=True, text=True, errors="replace")
    folder = os.path.join(result.stdout.strip(), "include")
    return [folder] if result.returncode == 0 and os.path.isdir(folder) else []


def system_includes(toolset, clang):
    """The configuration's IncludePath: clang's own headers, $(IncludePath) as MSVC's and the SDK's, then the project's
    own."""
    properties = project.projects(*CONFIGURATION)["gtasa"].properties
    folders = resource_includes(clang)
    for part in project.split_list(properties.get("IncludePath", "$(IncludePath)")):
        folders += toolset.includes if part == "$(IncludePath)" else [path_of(part)]
    return folders


def stem(path):
    """An object's name: modern.py's (the path from the root, its separators made underscores)."""
    return os.path.relpath(path, ROOT).replace(os.sep, "_").replace("/", "_").rsplit(".", 1)[0]


def compile_all(commands, jobs):
    """Runs (source, command) pairs: [(source, warnings, errors, output)]."""
    def one(job):
        source, line = job
        result = subprocess.run(line, capture_output=True, text=True, errors="replace")
        warnings, errors = [], []
        for text in result.stderr.splitlines():
            match = DIAGNOSTIC.match(text)
            if match:
                (errors if "error" in match.group(3) else warnings).append(text)
        if result.returncode and not errors:
            errors.append(result.stderr.strip().splitlines()[-1] if result.stderr.strip() else
                          f"exit {result.returncode}")
        return source, warnings, errors, result.stderr

    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        return list(pool.map(one, commands))


def write_overlay(folders, output):
    """modern.py's case-insensitive VFS overlay of these folders (None on Windows)."""
    if vc7.WINDOWS:
        return None
    import json

    def directory(path, name):
        contents = []
        for entry in sorted(os.listdir(path)):
            full = os.path.join(path, entry)
            if os.path.isdir(full):
                contents.append(directory(full, entry))
            elif os.path.isfile(full):
                contents.append({"type": "file", "name": entry, "external-contents": full})
        return {"type": "directory", "name": name, "contents": contents}

    roots, seen = [], set()
    for folder in folders:
        if folder not in seen and os.path.isdir(folder):
            seen.add(folder)
            roots.append(directory(folder, folder))
    path = os.path.join(output, "headers.yaml")
    with open(path, "w") as f:
        json.dump({"version": 0, "case-sensitive": "false", "roots": roots}, f)
    return path


def lower_case_libraries(toolset, extra, output):
    """The library folders as lld-link is given them: on Windows as they are; elsewhere, a folder of links named in
    lower case to every library in them (the SDK's are kernel32.Lib, User32.Lib...; the objects ask for kernel32.lib),
    the first folder's winning, as /LIBPATH's order does."""
    folders = toolset.libraries + extra
    if vc7.WINDOWS:
        return folders
    links = os.path.join(output, "lib")
    shutil.rmtree(links, ignore_errors=True)
    os.makedirs(links)
    for folder in folders:
        for name in sorted(os.listdir(folder)):
            target = os.path.join(links, name.lower())
            if name.lower().endswith(".lib") and not os.path.lexists(target):
                os.symlink(os.path.join(folder, name), target)
    return [links]


# The multiplayer client module (mp/README.md), built into the exe when GTASA_MP is set, as port/linux's GTASA_MP
# option does (mp/client/client.cmake): GTA_MP for the game's units, the module's own files as plain C++17, QuickJS,
# the bridge as a game unit, and the network core (mp/core, Rust) as a static library with the static C runtime.
MP = bool(os.environ.get("GTASA_MP"))
MP_LIBRARIES = ["ws2_32.lib", "userenv.lib", "ntdll.lib", "bcrypt.lib", "synchronization.lib"]


def mp_units(units, base, system_flags, obj, fixes, commands):
    """Adds the module's units to the commands; their objects."""
    client = os.path.join(ROOT, "mp", "client")
    includes = ["-I" + os.path.join(client, "include"), "-I" + os.path.join(ROOT, "mp", "core", "include")]
    assets = os.path.join(client, "assets").replace("\\", "/")
    plain = base + ["-xc++", "-std=c++17", "-fexceptions", "-fcxx-exceptions", "-D_CRT_SECURE_NO_WARNINGS",
                    f'-DMP_ASSETS_DIR="{assets}"'] + includes + system_flags
    game = next(unit for unit in units if unit.path.endswith("Core/Main.cpp"))
    bridge = base + CPP_FLAGS + settings_flags(game.settings, fixes) + includes + [
        "-I" + os.path.join(ROOT, "src", "Game"), "-I" + os.path.join(ROOT, "src", "RenderWare")] + system_flags
    sources = [(os.path.join(client, "src", name), plain) for name in ("client.cpp", "ui.cpp", "text.cpp",
                                                                        "script.cpp")]
    sources.append((os.path.join(client, "thirdparty", "quickjs", "quickjs-amalgam.c"),
                    base + C_FLAGS + ["-w", "-D_CRT_SECURE_NO_WARNINGS"] + system_flags))
    sources.append((os.path.join(client, "src", "game_bridge.cpp"), bridge))
    objects = []
    for source, flags in sources:
        target = os.path.join(obj, stem(source) + ".obj")
        commands.append((source, flags + ["-c", "-o", target, source]))
        objects.append(target)
    return objects


def mp_core():
    """Builds mp/core with cargo; its static library."""
    cargo = shutil.which("cargo") or os.path.join(os.path.expanduser("~"), ".cargo", "bin", "cargo.exe")
    target = "x86_64-pc-windows-msvc"
    environment = dict(os.environ, RUSTFLAGS="-C target-feature=+crt-static")
    result = subprocess.run([cargo, "build", "--release", "--package", "sao-core", "--target", target,
                             "--manifest-path", os.path.join(ROOT, "mp", "Cargo.toml")], env=environment)
    if result.returncode:
        sys.exit("cargo failed (mp/core)")
    return os.path.join(ROOT, "mp", "target", target, "release", "sao_core.lib")


def build_exe(clang, linker, args, opt_flags):
    """Compiles the Normal|x64 units and links them, with the renderers, into the output folder's gta_sa.exe."""
    toolset = Toolset(find_msvc(args.msvc), *find_winsdk(args.winsdk, args.winsdk_version))
    output = os.path.join(ROOT, "build", "modern-x64-" + ("opt" if args.opt else "link") +
                          ("-fixes" if args.fixes else "") + ("-mp" if MP else ""))
    obj = os.path.join(output, "obj")
    os.makedirs(obj, exist_ok=True)
    print(f"x64 C runtime and SDK: {toolset.describe()}")

    units = [unit for unit in project.units(*CONFIGURATION, kinds=("ClCompile",))]
    systems = system_includes(toolset, clang)
    locals_ = []
    for unit in units:
        locals_ += [path_of(folder) for folder in project.split_list(unit.settings.get("AdditionalIncludeDirectories",
                                                                                        ""))]
    overlay = write_overlay(list(dict.fromkeys(locals_)) + systems, output)
    base = [clang, TARGET] + FLAGS + (opt_flags if args.opt else []) + DEBUG_INFO
    if overlay:
        base += ["-ivfsoverlay", overlay]
    system_flags = [flag for folder in systems for flag in ("-isystem", folder)]
    if MP:
        base += ["-DGTA_MP", "-I" + os.path.join(ROOT, "mp", "client", "include")]

    commands, objects = [], []
    for unit in units:
        source = os.path.join(ROOT, *unit.path.split("/"))
        cpp = source.endswith(".cpp") or unit.settings.get("CompileAs") == "CompileAsCpp"
        target = os.path.join(obj, stem(source) + ".obj")
        commands.append((source, base + (CPP_FLAGS if cpp else C_FLAGS) + settings_flags(unit.settings, args.fixes) +
                         system_flags + ["-c", "-o", target, source]))
        objects.append(target)
    mp_objects = mp_units(units, base, system_flags, obj, args.fixes, commands) if MP else []
    results = compile_all(commands, args.jobs)
    counts = collections.Counter()
    with open(os.path.join(output, "report.tsv"), "w", newline="") as f:
        f.write("file\tresult\twarnings\terrors\tfirst error\n")
        for source, warnings, errors, text in results:
            status = "errors" if errors else "warnings" if warnings else "compiles"
            counts[status] += 1
            first = errors[0].replace("\t", " ") if errors else ""
            f.write(f"{os.path.relpath(source, ROOT)}\t{status}\t{len(warnings)}\t{len(errors)}\t{first}\n")
            if errors:
                print(build.tail(text, 2000), end="")
    print(f"{len(results)} files: {counts['compiles']} compile, {counts['warnings']} compile with warnings, "
          f"{counts['errors']} don't compile ({os.path.relpath(os.path.join(output, 'report.tsv'), ROOT)})")
    if counts["errors"]:
        return 1

    # the renderers (modernrender.py): the D3D9 units' objects renamed as the D3D9 set's, RWMBR's set after them
    def compile_flags(cpp):
        defines = [flag for flag in settings_flags(units[0].settings, args.fixes) if flag.startswith("-D")]
        return base + (CPP_FLAGS if cpp else C_FLAGS) + defines + [
            "-isystem", os.path.join(ROOT, "deps", "rw36", "RW36", "Graphics", "rwsdk", "include", "d3d9")] + \
            system_flags

    by_stem = {stem(os.path.join(ROOT, *unit.path.split("/"))): path for unit, path in zip(units, objects)}
    d3d9 = [by_stem[stem(os.path.join(ROOT, *source.split("/")))] for source in modernrender.D3D9_UNITS]
    modernrender.X64 = True
    render = modernrender.objects(clang, compile_flags, obj, output, d3d9, [p for p in objects if p not in d3d9])
    renamed = dict(zip(d3d9, render[:len(d3d9)]))
    objects = [renamed.get(path, path) for path in objects] + render[len(d3d9):]

    # the resources: the 32-bit clang exe's .res (no machine in it)
    objects.append(build.compile_resources(nonmatching=True))
    objects += mp_objects

    link_definitions = project.projects(*CONFIGURATION)["gtasa"].definitions.get("Link", {})
    extra = [path_of(folder) for folder in project.split_list(link_definitions.get("AdditionalLibraryDirectories",
                                                                                     ""))]
    libraries = project.split_list(link_definitions.get("AdditionalDependencies", "")) + DEFAULT_LIBRARIES
    if MP:
        objects.append(mp_core())
        libraries += MP_LIBRARIES
    delayed = project.split_list(link_definitions.get("DelayLoadDLLs", ""))
    exe = os.path.join(output, "gta_sa.exe")
    flags = (LINK_FLAGS + [f"/LIBPATH:{folder}" for folder in lower_case_libraries(toolset, extra, output)] +
             [f"/DELAYLOAD:{name}" for name in delayed] +
             [f"/OUT:{exe}", f"/MAP:{exe[:-4]}.map", "/DEBUG", f"/PDB:{exe[:-4]}.pdb"])
    rsp = os.path.join(output, "link.rsp")
    with open(rsp, "w", encoding="utf-8", newline="\n") as f:
        quoted = [f'{flag.split(":", 1)[0]}:"{flag.split(":", 1)[1]}"'
                  if flag.startswith(("/OUT:", "/MAP:", "/PDB:", "/LIBPATH:")) else flag for flag in flags]
        # by name, in lower case elsewhere than Windows, as lower_case_libraries' links are named
        names = libraries if vc7.WINDOWS else [name.lower() for name in libraries]
        f.write("\n".join(quoted + [f'"{path}"' for path in objects] + names) + "\n")
    result = subprocess.run([linker, "@" + rsp], capture_output=True, text=True, errors="replace")
    log = result.stdout + result.stderr
    with open(os.path.join(output, "link.log"), "w") as f:
        f.write(log)
    if result.returncode:
        print(build.tail(log, 4000), end="")
        sys.exit("lld-link failed")
    warnings = [line for line in log.splitlines() if "warning" in line]
    print(f"linked {os.path.relpath(exe, ROOT)} ({len(objects)} objects, {len(warnings)} warnings in link.log)")
    # the DLLs the project copies next to its exe
    for item in project.units(*CONFIGURATION, kinds=("CopyFileToFolders",)):
        source = os.path.join(ROOT, *item.path.split("/"))
        if os.path.isfile(source):
            shutil.copy2(source, output)
        else:
            print(f"not there, not copied: {item.path}")
    if not linksymbols.run(exe):
        return 1
    return 0

# zygisk_loader/package_module.py
# Python 3.10+ | Windows/Linux/CI | Build arm64-v8a Zygisk loader, validate ELF64 headers, & package flashable zip
from __future__ import annotations

import argparse
import os
import struct
import subprocess
import sys
import zipfile
from pathlib import Path
import shutil

DEFAULT_API_LEVEL = 24
ELF_MAGIC = b"\x7fELF"
ELFCLASS64 = 2
ELFDATA2LSB = 1
ET_DYN = 3
EM_AARCH64 = 183
PT_LOAD = 1
PT_DYNAMIC = 2
MIN_PAGE_ALIGN = 16384


def run_checked(cmd: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    proc = subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        text=True,
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"Command failed ({proc.returncode}): {' '.join(cmd)}\n"
            f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
        )
    return proc


def discover_sdk_dirs() -> list[Path]:
    dirs: list[Path] = []
    local_app = os.environ.get("LOCALAPPDATA")
    candidates = [
        os.environ.get("ANDROID_SDK_ROOT"),
        os.environ.get("ANDROID_HOME"),
        str(Path(local_app) / "Android" / "Sdk") if local_app else None,
        r"C:\platform-tools" if os.name == "nt" else None,
        "/usr/local/lib/android/sdk" if os.name != "nt" else None,
    ]
    for c in candidates:
        if not c:
            continue
        p = Path(c)
        if not p.is_dir():
            continue
        dirs.append(p)
        for sub in ("platform-tools",):
            sp = p / sub
            if sp.is_dir():
                dirs.append(sp)
        for sub in ("build-tools", "cmake"):
            sp = p / sub
            if sp.is_dir():
                for ver in sorted(sp.iterdir(), reverse=True):
                    b = ver / "bin" if sub == "cmake" else ver
                    if b.is_dir():
                        dirs.append(b)
    return dirs


def find_tool(name: str, extra_dirs: list[Path]) -> Path:
    found = shutil.which(name)
    if found:
        return Path(found)
    exts = [".exe", ".bat", ".cmd", ""] if os.name == "nt" else [""]
    for d in extra_dirs:
        if not d.is_dir():
            continue
        for ext in exts:
            candidate = d / f"{name}{ext}"
            if candidate.is_file():
                return candidate
    raise FileNotFoundError(f"Required tool not found on PATH or SDK dirs: {name}")


def discover_ndk(explicit_ndk: str | None) -> Path:
    if explicit_ndk:
        p = Path(explicit_ndk)
        if (p / "build" / "cmake" / "android.toolchain.cmake").is_file():
            return p
        raise FileNotFoundError(f"Invalid NDK path: {p}")

    for env_key in ("ANDROID_NDK_LATEST_HOME", "ANDROID_NDK_HOME", "ANDROID_NDK_ROOT", "NDK_HOME"):
        val = os.environ.get(env_key)
        if val and (Path(val) / "build" / "cmake" / "android.toolchain.cmake").is_file():
            return Path(val)

    for sdk in discover_sdk_dirs():
        ndk_root = sdk / "ndk"
        if ndk_root.is_dir():
            for ver in sorted(ndk_root.iterdir(), reverse=True):
                if (ver / "build" / "cmake" / "android.toolchain.cmake").is_file():
                    return ver

    raise FileNotFoundError("Android NDK not found. Set ANDROID_NDK_HOME or pass --ndk-dir.")


def build_cmake_target(src_dir: Path, build_dir: Path, ndk_dir: Path, api_level: int, output_name: str) -> Path:
    sdk_dirs = discover_sdk_dirs()
    cmake = find_tool("cmake", sdk_dirs)
    toolchain = ndk_dir / "build" / "cmake" / "android.toolchain.cmake"
    build_dir.mkdir(parents=True, exist_ok=True)

    cmd = [
        str(cmake),
        "-S",
        str(src_dir),
        "-B",
        str(build_dir),
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        "-DANDROID_ABI=arm64-v8a",
        f"-DANDROID_PLATFORM=android-{api_level}",
        "-DCMAKE_BUILD_TYPE=Release",
    ]
    try:
        ninja = find_tool("ninja", sdk_dirs)
        cmd.extend(["-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={ninja}"])
    except FileNotFoundError:
        pass

    run_checked(cmd)
    run_checked([str(cmake), "--build", str(build_dir), "--config", "Release"])

    out = build_dir / output_name
    if not out.is_file():
        matches = list(build_dir.rglob(output_name))
        if not matches:
            raise FileNotFoundError(f"Expected {output_name} missing under {build_dir}")
        out = matches[0]
    return out


def validate_elf64_arm64(so_path: Path) -> None:
    data = so_path.read_bytes()
    if len(data) < 64:
        raise ValueError(f"{so_path}: file smaller than Elf64_Ehdr")

    e_ident = data[:16]
    if e_ident[:4] != ELF_MAGIC or e_ident[4] != ELFCLASS64 or e_ident[5] != ELFDATA2LSB:
        raise ValueError(f"{so_path}: not a little-endian ELF64 binary")

    e_type, e_machine, _e_ver, _e_entry, e_phoff, _e_shoff, _e_flags, e_ehsize, e_phentsize, e_phnum = struct.unpack_from(
        "<HHIQQQIHHH", data, 16
    )
    if e_type != ET_DYN or e_machine != EM_AARCH64:
        raise ValueError(f"{so_path}: expected ET_DYN EM_AARCH64 (got type={e_type} machine={e_machine})")
    if e_ehsize != 64 or e_phentsize != 56 or e_phnum == 0:
        raise ValueError(f"{so_path}: unexpected ELF64 header geometry")
    if e_phoff + e_phnum * e_phentsize > len(data):
        raise ValueError(f"{so_path}: program header table out of bounds")

    load_count = 0
    has_dynamic = False
    min_align = None
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, _p_flags, p_offset, _p_vaddr, _p_paddr, p_filesz, p_memsz, p_align = struct.unpack_from(
            "<IIQQQQQQ", data, off
        )
        if p_type == PT_LOAD:
            if p_filesz > p_memsz or p_offset + p_filesz > len(data):
                raise ValueError(f"{so_path}: PT_LOAD[{i}] bounds invalid")
            load_count += 1
            min_align = p_align if min_align is None else min(min_align, p_align)
        elif p_type == PT_DYNAMIC:
            has_dynamic = True

    if load_count == 0 or not has_dynamic:
        raise ValueError(f"{so_path}: missing PT_LOAD or PT_DYNAMIC")
    if min_align is None or min_align < MIN_PAGE_ALIGN:
        raise ValueError(f"{so_path}: PT_LOAD alignment {min_align} < {MIN_PAGE_ALIGN}")


def write_zip_entry(zf: zipfile.ZipFile, arcname: str, data: bytes, unix_mode: int) -> None:
    info = zipfile.ZipInfo(arcname)
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = (unix_mode & 0xFFFF) << 16
    zf.writestr(info, data)


def package_zip(
    module_dir: Path,
    zygisk_so: Path,
    payload_so: Path,
    offsets_json: Path | None,
    out_zip: Path,
) -> Path:
    validate_elf64_arm64(zygisk_so)
    validate_elf64_arm64(payload_so)

    out_zip.parent.mkdir(parents=True, exist_ok=True)
    lf_text_files = {
        "module.prop": 0o644,
        "customize.sh": 0o755,
        "post-fs-data.sh": 0o755,
        "service.sh": 0o755,
        "uninstall.sh": 0o755,
        "META-INF/com/google/android/update-binary": 0o755,
        "META-INF/com/google/android/updater-script": 0o644,
    }

    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for rel_str, mode in lf_text_files.items():
            src = module_dir / rel_str
            if not src.is_file():
                raise FileNotFoundError(f"Required module file missing: {src}")
            normalized = src.read_bytes().replace(b"\r\n", b"\n")
            write_zip_entry(zf, rel_str, normalized, mode)

        write_zip_entry(zf, "zygisk/arm64-v8a.so", zygisk_so.read_bytes(), 0o755)
        write_zip_entry(zf, "payload/libpool_telemetry.so", payload_so.read_bytes(), 0o755)

        if offsets_json and offsets_json.is_file():
            write_zip_entry(zf, "payload/offsets.json", offsets_json.read_bytes().replace(b"\r\n", b"\n"), 0o644)

    return out_zip


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    zygisk_dir = repo_root / "zygisk_loader"
    loader_dir = repo_root / "loader_arm64"
    default_offsets = repo_root / "apk_pipeline" / "offsets.json"
    default_ci_so = repo_root / "apk_pipeline" / "ci_native" / "libpool_telemetry.so"

    parser = argparse.ArgumentParser(description="Build and package 8BallPool Zygisk arm64-v8a module.")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_build = sub.add_parser("build-zygisk", help="Compile zygisk/arm64-v8a.so via NDK + CMake.")
    p_build.add_argument("--ndk-dir", default=None)
    p_build.add_argument("--api", type=int, default=DEFAULT_API_LEVEL)

    p_pkg = sub.add_parser("package", help="Build Zygisk module and create flashable zip.")
    p_pkg.add_argument("--ndk-dir", default=None)
    p_pkg.add_argument("--api", type=int, default=DEFAULT_API_LEVEL)
    p_pkg.add_argument("--zygisk-so", default=None, help="Prebuilt arm64-v8a.so (skip building zygisk_loader)")
    p_pkg.add_argument("--payload-so", default=None, help="Prebuilt libpool_telemetry.so")
    p_pkg.add_argument("--offsets", default=str(default_offsets))
    p_pkg.add_argument("--out-zip", default=str(zygisk_dir / "dist" / "pool_telemetry_zygisk-arm64.zip"))

    p_push = sub.add_parser("push", help="Push packaged module zip to /sdcard/Download via ADB.")
    p_push.add_argument("--zip", default=str(zygisk_dir / "dist" / "pool_telemetry_zygisk-arm64.zip"))
    p_push.add_argument("--serial", default="")

    args = parser.parse_args()

    if args.cmd == "build-zygisk":
        ndk = discover_ndk(args.ndk_dir)
        out_so = build_cmake_target(zygisk_dir, zygisk_dir / "build_arm64", ndk, args.api, "arm64-v8a.so")
        validate_elf64_arm64(out_so)
        print(f"[ok] Built and validated Zygisk loader: {out_so}")
        return 0

    if args.cmd == "package":
        ndk: Path | None = None
        if args.zygisk_so:
            zygisk_so = Path(args.zygisk_so)
        else:
            ndk = discover_ndk(args.ndk_dir)
            zygisk_so = build_cmake_target(zygisk_dir, zygisk_dir / "build_arm64", ndk, args.api, "arm64-v8a.so")

        if args.payload_so:
            payload_so = Path(args.payload_so)
        elif (loader_dir / "build_arm64" / "libpool_telemetry.so").is_file():
            payload_so = loader_dir / "build_arm64" / "libpool_telemetry.so"
        elif default_ci_so.is_file():
            payload_so = default_ci_so
        else:
            if ndk is None:
                ndk = discover_ndk(args.ndk_dir)
            payload_so = build_cmake_target(loader_dir, loader_dir / "build_arm64", ndk, args.api, "libpool_telemetry.so")

        offsets = Path(args.offsets) if args.offsets else None
        out_zip = package_zip(zygisk_dir / "module", zygisk_so, payload_so, offsets, Path(args.out_zip))
        print(f"[ok] Packaged Zygisk module zip: {out_zip} ({out_zip.stat().st_size} bytes)")
        return 0

    if args.cmd == "push":
        zip_path = Path(args.zip)
        if not zip_path.is_file():
            raise FileNotFoundError(f"Module zip not found: {zip_path}")
        adb_args = ["adb"]
        if args.serial:
            adb_args.extend(["-s", args.serial])
        run_checked([*adb_args, "push", str(zip_path), f"/sdcard/Download/{zip_path.name}"])
        print(f"[ok] Pushed to /sdcard/Download/{zip_path.name}. Flash in Magisk/KernelSU/APatch and reboot.")
        return 0

    return 1


if __name__ == "__main__":
    sys.exit(main())

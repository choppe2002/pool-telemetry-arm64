# apk_pipeline/repack_pipeline.py
# Python 3.10+ | Windows/Linux/CI | Android NDK arm64-v8a build, split-APK repack, 16KB align, sign & ADB deploy
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

ANDROID_NS = "http://schemas.android.com/apk/res/android"
DEFAULT_PKG = "com.miniclip.eightballpool"
DEFAULT_ENTRY_CLASS = "com.miniclip.eightballpool.EightBallPoolActivity"
DEFAULT_API_LEVEL = 24
SMALI_REL_PATH = Path("com/telemetry/LoaderBridge.smali")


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


def find_tool(name: str, extra_dirs: list[Path] | None = None) -> Path:
    found = shutil.which(name)
    if found:
        return Path(found)
    if extra_dirs:
        exts = [".exe", ".bat", ".cmd", ""] if os.name == "nt" else [""]
        for d in extra_dirs:
            if not d.is_dir():
                continue
            for ext in exts:
                candidate = d / f"{name}{ext}"
                if candidate.is_file():
                    return candidate
    raise FileNotFoundError(f"Required tool not found on PATH or SDK dirs: {name}")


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
        if p.is_dir():
            dirs.append(p)
            pt = p / "platform-tools"
            if pt.is_dir():
                dirs.append(pt)
            bt = p / "build-tools"
            if bt.is_dir():
                versions = sorted(bt.iterdir(), reverse=True)
                dirs.extend(v for v in versions if v.is_dir())
            cm = p / "cmake"
            if cm.is_dir():
                for ver in sorted(cm.iterdir(), reverse=True):
                    b = ver / "bin"
                    if b.is_dir():
                        dirs.append(b)
    return dirs


def discover_ndk(explicit_ndk: str | None) -> Path:
    if explicit_ndk:
        p = Path(explicit_ndk)
        if (p / "build" / "cmake" / "android.toolchain.cmake").is_file():
            return p
        raise FileNotFoundError(f"Invalid NDK path (missing android.toolchain.cmake): {p}")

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


def build_native_library(loader_dir: Path, ndk_dir: Path, api_level: int) -> Path:
    sdk_dirs = discover_sdk_dirs()
    cmake = find_tool("cmake", sdk_dirs)
    toolchain = ndk_dir / "build" / "cmake" / "android.toolchain.cmake"
    build_dir = loader_dir / "build_arm64"
    build_dir.mkdir(parents=True, exist_ok=True)

    configure_cmd = [
        str(cmake),
        "-S",
        str(loader_dir),
        "-B",
        str(build_dir),
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        "-DANDROID_ABI=arm64-v8a",
        f"-DANDROID_PLATFORM=android-{api_level}",
        "-DCMAKE_BUILD_TYPE=Release",
    ]
    try:
        ninja = find_tool("ninja", sdk_dirs)
        configure_cmd.extend(["-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={ninja}"])
    except FileNotFoundError:
        pass

    run_checked(configure_cmd)
    run_checked([str(cmake), "--build", str(build_dir), "--config", "Release"])

    so_path = build_dir / "libpool_telemetry.so"
    if not so_path.is_file():
        matches = list(build_dir.rglob("libpool_telemetry.so"))
        if not matches:
            raise FileNotFoundError(f"Build completed but libpool_telemetry.so missing in {build_dir}")
        so_path = matches[0]
    return so_path


def verify_adb_device(adb: Path, serial: str | None) -> list[str]:
    base = [str(adb)]
    if serial:
        base.extend(["-s", serial])
    res = run_checked([str(adb), "devices"])
    lines = [ln.strip() for ln in res.stdout.splitlines()[1:] if ln.strip()]
    online = [ln.split()[0] for ln in lines if "\tdevice" in ln]
    if not online:
        raise RuntimeError("No online ADB device detected. Connect device with USB debugging enabled.")
    if serial and serial not in online:
        raise RuntimeError(f"Requested ADB serial {serial} not in online devices: {online}")
    return base


def pull_installed_apks(adb_base: list[str], package_name: str, backup_dir: Path) -> list[Path]:
    res = run_checked([*adb_base, "shell", "pm", "path", package_name])
    remote_paths = [
        ln.removeprefix("package:").strip()
        for ln in res.stdout.splitlines()
        if ln.strip().startswith("package:")
    ]
    if not remote_paths:
        raise RuntimeError(f"Package {package_name} is not installed on target device.")

    backup_dir.mkdir(parents=True, exist_ok=True)
    pulled: list[Path] = []
    for rp in remote_paths:
        dst = backup_dir / Path(rp).name
        run_checked([*adb_base, "pull", rp, str(dst)])
        pulled.append(dst)
    return pulled


def select_entry_class(manifest_path: Path) -> str:
    tree = ET.parse(manifest_path)
    root = tree.getroot()
    pkg = root.attrib.get("package", "")
    app = root.find("application")
    if app is not None:
        app_name = app.attrib.get(f"{{{ANDROID_NS}}}name")
        if app_name:
            return f"{pkg}{app_name}" if app_name.startswith(".") else app_name

        for act in app.findall("activity"):
            for intent in act.findall("intent-filter"):
                actions = {a.attrib.get(f"{{{ANDROID_NS}}}name") for a in intent.findall("action")}
                if "android.intent.action.MAIN" in actions:
                    act_name = act.attrib.get(f"{{{ANDROID_NS}}}name", "")
                    if act_name:
                        return f"{pkg}{act_name}" if act_name.startswith(".") else act_name

    raise RuntimeError(f"Could not determine Application or MAIN Activity class in {manifest_path}")


def find_smali_file(decompiled_dir: Path, fqcn: str) -> Path:
    rel = Path(*fqcn.split(".")).with_suffix(".smali")
    for candidate in sorted(decompiled_dir.glob("smali*")):
        target = candidate / rel
        if target.is_file():
            return target
    raise FileNotFoundError(f"Smali class file not found for {fqcn} under {decompiled_dir}")


def patch_entry_smali(smali_path: Path) -> None:
    text = smali_path.read_text(encoding="utf-8")
    load_call = "    invoke-static {}, Lcom/telemetry/LoaderBridge;->ensureLoaded()Z\n"
    if "Lcom/telemetry/LoaderBridge;->ensureLoaded()Z" in text:
        return

    oncreate_pat = re.compile(
        r"(\.method\s+[^\n]*\bonCreate\([^\n]*\)V\s*\n(?:[ \t]*\.(?:registers|locals)\s+\d+\s*\n))",
        re.MULTILINE,
    )
    match = oncreate_pat.search(text)
    if match:
        idx = match.end()
        patched = text[:idx] + "\n" + load_call + text[idx:]
        smali_path.write_text(patched, encoding="utf-8")
        return

    clinit_block = (
        "\n.method static constructor <clinit>()V\n"
        "    .registers 0\n\n"
        f"{load_call}"
        "    return-void\n"
        ".end method\n"
    )
    clinit_pat = re.compile(
        r"(\.method\s+[^\n]*\b<clinit>\(\)V\s*\n(?:[ \t]*\.(?:registers|locals)\s+\d+\s*\n))",
        re.MULTILINE,
    )
    cmatch = clinit_pat.search(text)
    if cmatch:
        idx = cmatch.end()
        patched = text[:idx] + "\n" + load_call + text[idx:]
        smali_path.write_text(patched, encoding="utf-8")
        return

    smali_path.write_text(text + clinit_block, encoding="utf-8")


def ensure_so_uncompressed_in_apktool_yml(apktool_yml: Path) -> None:
    if not apktool_yml.is_file():
        return
    text = apktool_yml.read_text(encoding="utf-8")
    if re.search(r"^\s*-\s+so\s*$", text, flags=re.MULTILINE):
        return
    if "doNotCompress:" in text:
        updated = text.replace("doNotCompress:\n", "doNotCompress:\n- so\n", 1)
    else:
        updated = text.rstrip() + "\ndoNotCompress:\n- so\n"
    apktool_yml.write_text(updated, encoding="utf-8")


def ensure_keystore(keystore_path: Path) -> None:
    if keystore_path.is_file():
        return
    keytool = find_tool("keytool")
    keystore_path.parent.mkdir(parents=True, exist_ok=True)
    run_checked([
        str(keytool),
        "-genkeypair",
        "-v",
        "-keystore",
        str(keystore_path),
        "-storepass",
        "android",
        "-alias",
        "telemetry_dev",
        "-keypass",
        "android",
        "-keyalg",
        "RSA",
        "-keysize",
        "2048",
        "-validity",
        "10000",
        "-dname",
        "CN=TelemetryDev,OU=Local,O=Local,L=Local,S=Local,C=US",
    ])


def find_apktool_cmd(sdk_dirs: list[Path]) -> list[str]:
    try:
        return [str(find_tool("apktool", sdk_dirs))]
    except FileNotFoundError:
        jar = Path(__file__).resolve().parent / "tools" / "apktool.jar"
        if jar.is_file():
            java = find_tool("java")
            return [str(java), "-Xmx2048m", "-jar", str(jar)]
        raise


def sign_apk(input_apk: Path, output_apk: Path, keystore_path: Path, sdk_dirs: list[Path]) -> None:
    ensure_keystore(keystore_path)
    output_apk.parent.mkdir(parents=True, exist_ok=True)

    uber_jar = Path(__file__).resolve().parent / "tools" / "uber-apk-signer.jar"
    try:
        zipalign = find_tool("zipalign", sdk_dirs)
        apksigner = find_tool("apksigner", sdk_dirs)
    except FileNotFoundError:
        if not uber_jar.is_file():
            raise
        java = find_tool("java")
        with tempfile.TemporaryDirectory(prefix="apk_uber_sign_") as tmp_str:
            tmp_dir = Path(tmp_str)
            run_checked([
                str(java),
                "-jar",
                str(uber_jar),
                "--apks",
                str(input_apk),
                "--ks",
                str(keystore_path),
                "--ksPass",
                "android",
                "--ksAlias",
                "telemetry_dev",
                "--ksKeyPass",
                "android",
                "--out",
                str(tmp_dir),
                "--allowResign",
            ])
            signed_files = list(tmp_dir.glob("*.apk"))
            if not signed_files:
                raise RuntimeError(f"uber-apk-signer produced no APK in {tmp_dir}")
            shutil.copy2(signed_files[0], output_apk)
        return

    with tempfile.TemporaryDirectory(prefix="apk_sign_") as tmp_str:
        aligned_apk = Path(tmp_str) / f"{input_apk.stem}_aligned.apk"
        # Prefer 16 KB page alignment (-P 16) for Android 15+/targetSdk 36; fall back to 4 KB (-p)
        proc = subprocess.run(
            [str(zipalign), "-f", "-P", "16", "4", str(input_apk), str(aligned_apk)],
            text=True,
            capture_output=True,
            check=False,
        )
        if proc.returncode != 0:
            run_checked([str(zipalign), "-f", "-p", "4", str(input_apk), str(aligned_apk)])

        run_checked([
            str(apksigner),
            "sign",
            "--ks",
            str(keystore_path),
            "--ks-pass",
            "pass:android",
            "--ks-key-alias",
            "telemetry_dev",
            "--key-pass",
            "pass:android",
            "--out",
            str(output_apk),
            str(aligned_apk),
        ])


def next_smali_dir(decompiled_dir: Path) -> Path:
    max_idx = 1
    for d in decompiled_dir.glob("smali*"):
        if d.name == "smali":
            max_idx = max(max_idx, 1)
        elif d.name.startswith("smali_classes"):
            suffix = d.name.removeprefix("smali_classes")
            if suffix.isdigit():
                max_idx = max(max_idx, int(suffix))
    return decompiled_dir / f"smali_classes{max_idx + 1}"


def is_apk_sig_entry(name: str) -> bool:
    upper = name.upper()
    if not upper.startswith("META-INF/"):
        return False
    return (
        upper == "META-INF/MANIFEST.MF"
        or upper.endswith(".SF")
        or upper.endswith(".RSA")
        or upper.endswith(".DSA")
        or upper.endswith(".EC")
    )


def inject_so_into_split_apk(
    split_apk: Path,
    so_path: Path,
    output_apk: Path,
    keystore_path: Path,
    sdk_dirs: list[Path],
) -> None:
    with tempfile.TemporaryDirectory(prefix="split_repack_") as tmp_str:
        unsigned_split = Path(tmp_str) / f"{split_apk.stem}_unsigned.apk"
        target_member = "lib/arm64-v8a/libpool_telemetry.so"
        with zipfile.ZipFile(split_apk, "r") as zin, zipfile.ZipFile(unsigned_split, "w") as zout:
            for item in zin.infolist():
                if is_apk_sig_entry(item.filename) or item.filename == target_member:
                    continue
                data = zin.read(item.filename)
                zi = zipfile.ZipInfo(item.filename, date_time=item.date_time)
                zi.compress_type = item.compress_type
                zi.external_attr = item.external_attr
                zout.writestr(zi, data, compress_type=item.compress_type)
            zout.write(so_path, arcname=target_member, compress_type=zipfile.ZIP_STORED)
        sign_apk(unsigned_split, output_apk, keystore_path, sdk_dirs)


def repackage_apk_fast(
    base_apk: Path,
    so_path: Path | None,
    bridge_smali: Path,
    output_apk: Path,
    keystore_path: Path,
    sdk_dirs: list[Path],
    entry_class: str,
) -> bool:
    tools_dir = Path(__file__).resolve().parent / "tools"
    baksmali_jar = tools_dir / "baksmali.jar"
    smali_jar = tools_dir / "smali.jar"
    if not (entry_class and baksmali_jar.is_file() and smali_jar.is_file()):
        return False

    java = find_tool("java")
    descriptor = f"L{entry_class.replace('.', '/')};".encode("utf-8")

    with zipfile.ZipFile(base_apk, "r") as zf:
        dex_names = [n for n in zf.namelist() if re.fullmatch(r"classes\d*\.dex", n)]
        target_dex_name = None
        max_dex_idx = 1
        for dn in dex_names:
            m = re.fullmatch(r"classes(\d*)\.dex", dn)
            if m and m.group(1):
                max_dex_idx = max(max_dex_idx, int(m.group(1)))
            if target_dex_name is None and descriptor in zf.read(dn):
                target_dex_name = dn
        if not target_dex_name:
            raise RuntimeError(f"Class descriptor {descriptor.decode()} not found in any classes*.dex of {base_apk}")
        dex_compress = zf.getinfo(target_dex_name).compress_type

    next_dex_name = f"classes{max_dex_idx + 1}.dex"

    with tempfile.TemporaryDirectory(prefix="apk_fast_") as tmp_str:
        tmp_dir = Path(tmp_str)
        raw_dex = tmp_dir / target_dex_name
        smali_target_dir = tmp_dir / "smali_target"
        patched_dex = tmp_dir / f"patched_{target_dex_name}"
        smali_bridge_dir = tmp_dir / "smali_bridge"
        bridge_dex = tmp_dir / next_dex_name
        unsigned_apk = tmp_dir / "unsigned_base.apk"

        with zipfile.ZipFile(base_apk, "r") as zf:
            raw_dex.write_bytes(zf.read(target_dex_name))

        run_checked([str(java), "-Xmx1024m", "-jar", str(baksmali_jar), "d", str(raw_dex), "-o", str(smali_target_dir)])

        entry_smali = smali_target_dir / Path(*entry_class.split(".")).with_suffix(".smali")
        if not entry_smali.is_file():
            raise FileNotFoundError(f"Expected smali file missing after baksmali: {entry_smali}")
        patch_entry_smali(entry_smali)

        run_checked([str(java), "-Xmx1024m", "-jar", str(smali_jar), "a", str(smali_target_dir), "-o", str(patched_dex)])

        bridge_dst = smali_bridge_dir / SMALI_REL_PATH
        bridge_dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(bridge_smali, bridge_dst)
        run_checked([str(java), "-Xmx512m", "-jar", str(smali_jar), "a", str(smali_bridge_dir), "-o", str(bridge_dex)])

        with zipfile.ZipFile(base_apk, "r") as zin, zipfile.ZipFile(unsigned_apk, "w") as zout:
            for item in zin.infolist():
                if is_apk_sig_entry(item.filename):
                    continue
                if item.filename == target_dex_name:
                    zout.write(patched_dex, arcname=target_dex_name, compress_type=dex_compress)
                    continue
                if so_path and item.filename == "lib/arm64-v8a/libpool_telemetry.so":
                    continue
                data = zin.read(item.filename)
                zi = zipfile.ZipInfo(item.filename, date_time=item.date_time)
                zi.compress_type = item.compress_type
                zi.external_attr = item.external_attr
                zout.writestr(zi, data, compress_type=item.compress_type)

            zout.write(bridge_dex, arcname=next_dex_name, compress_type=dex_compress)
            if so_path is not None:
                zout.write(so_path, arcname="lib/arm64-v8a/libpool_telemetry.so", compress_type=zipfile.ZIP_STORED)

        sign_apk(unsigned_apk, output_apk, keystore_path, sdk_dirs)
    return True


def repackage_apk(
    base_apk: Path,
    so_path: Path | None,
    bridge_smali: Path,
    output_apk: Path,
    keystore_path: Path,
    sdk_dirs: list[Path],
    entry_class: str = DEFAULT_ENTRY_CLASS,
) -> None:
    if repackage_apk_fast(base_apk, so_path, bridge_smali, output_apk, keystore_path, sdk_dirs, entry_class):
        return

    apktool_cmd = find_apktool_cmd(sdk_dirs)
    with tempfile.TemporaryDirectory(prefix="apk_repack_") as tmp_str:
        tmp_dir = Path(tmp_str)
        decoded = tmp_dir / "decoded"
        unsigned_apk = tmp_dir / "unsigned.apk"

        decode_cmd = [*apktool_cmd, "d", "-f"]
        if entry_class:
            decode_cmd.append("--no-res")
        decode_cmd.extend([str(base_apk), "-o", str(decoded)])
        run_checked(decode_cmd)

        entry_fqcn = entry_class if entry_class else select_entry_class(decoded / "AndroidManifest.xml")
        entry_smali = find_smali_file(decoded, entry_fqcn)
        patch_entry_smali(entry_smali)

        smali_dst = next_smali_dir(decoded) / SMALI_REL_PATH
        smali_dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(bridge_smali, smali_dst)

        if so_path is not None:
            lib_dst = decoded / "lib" / "arm64-v8a" / "libpool_telemetry.so"
            lib_dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(so_path, lib_dst)

        ensure_so_uncompressed_in_apktool_yml(decoded / "apktool.yml")

        run_checked([*apktool_cmd, "b", str(decoded), "-o", str(unsigned_apk)])
        sign_apk(unsigned_apk, output_apk, keystore_path, sdk_dirs)


def install_apks(adb_base: list[str], apks: list[Path], package_name: str, offsets_file: Path | None) -> None:
    subprocess.run([*adb_base, "uninstall", package_name], check=False, capture_output=True)
    if len(apks) == 1:
        run_checked([*adb_base, "install", "-r", str(apks[0])])
    else:
        run_checked([*adb_base, "install-multiple", "-r", *[str(a) for a in apks]])

    if offsets_file and offsets_file.is_file():
        remote_dir = f"/sdcard/Android/data/{package_name}/files"
        run_checked([*adb_base, "shell", "mkdir", "-p", remote_dir])
        run_checked([*adb_base, "push", str(offsets_file), f"{remote_dir}/offsets.json"])


def main() -> int:
    root_dir = Path(__file__).resolve().parent.parent
    pipeline_dir = Path(__file__).resolve().parent

    parser = argparse.ArgumentParser(description="Build loader_arm64 and repackage/deploy non-root APK")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_build = sub.add_parser("build-so", help="Compile libpool_telemetry.so for arm64-v8a")
    p_build.add_argument("--ndk-dir", default=None)
    p_build.add_argument("--api", type=int, default=DEFAULT_API_LEVEL)

    p_repack = sub.add_parser("repack", help="Pull or use local APK(s), inject .so + smali bridge, sign & install")
    p_repack.add_argument("--package", default=DEFAULT_PKG)
    p_repack.add_argument("--entry-class", default=DEFAULT_ENTRY_CLASS)
    p_repack.add_argument("--serial", default=None)
    p_repack.add_argument("--base-apk", type=Path, default=None)
    p_repack.add_argument("--split-apk", type=Path, action="append", default=[])
    p_repack.add_argument("--so-path", type=Path, default=None)
    p_repack.add_argument("--ndk-dir", default=None)
    p_repack.add_argument("--api", type=int, default=DEFAULT_API_LEVEL)
    p_repack.add_argument("--offsets", type=Path, default=pipeline_dir / "offsets.json")
    p_repack.add_argument("--out-dir", type=Path, default=pipeline_dir / "dist")
    p_repack.add_argument("--keystore", type=Path, default=pipeline_dir / "debug_telemetry.jks")
    p_repack.add_argument("--skip-install", action="store_true")

    p_restore = sub.add_parser("restore", help="Reinstall backed-up original APKs from apk_pipeline/backup")
    p_restore.add_argument("--package", default=DEFAULT_PKG)
    p_restore.add_argument("--serial", default=None)

    args = parser.parse_args()
    sdk_dirs = discover_sdk_dirs()

    if args.cmd == "build-so":
        ndk_dir = discover_ndk(args.ndk_dir)
        so_path = build_native_library(root_dir / "loader_arm64", ndk_dir, args.api)
        print(f"Built native module: {so_path}")
        return 0

    backup_dir = pipeline_dir / "backup"

    if args.cmd == "restore":
        adb = find_tool("adb", sdk_dirs)
        adb_base = verify_adb_device(adb, args.serial)
        backups = sorted(backup_dir.glob("*.apk"))
        if not backups:
            raise FileNotFoundError(f"No backed-up APKs found in {backup_dir}")
        install_apks(adb_base, backups, args.package, None)
        print(f"Restored original package {args.package} from {backup_dir}")
        return 0

    needs_adb = (args.base_apk is None) or (not args.skip_install)
    adb_base: list[str] = []
    if needs_adb:
        adb = find_tool("adb", sdk_dirs)
        adb_base = verify_adb_device(adb, args.serial)

    so_path = args.so_path
    if not so_path:
        ndk_dir = discover_ndk(args.ndk_dir)
        so_path = build_native_library(root_dir / "loader_arm64", ndk_dir, args.api)

    if args.base_apk:
        pulled_apks = [args.base_apk, *args.split_apk]
    else:
        pulled_apks = pull_installed_apks(adb_base, args.package, backup_dir)

    base_apk = next((p for p in pulled_apks if p.name == "base.apk"), pulled_apks[0])
    extra_splits = [p for p in pulled_apks if p != base_apk]

    dist_dir: Path = args.out_dir
    dist_dir.mkdir(parents=True, exist_ok=True)
    keystore_path: Path = args.keystore

    arm64_split = next((p for p in extra_splits if "arm64" in p.name.lower()), None)
    signed_base = dist_dir / "base_signed.apk"
    repackage_apk(
        base_apk=base_apk,
        so_path=None if arm64_split else so_path,
        bridge_smali=pipeline_dir / "LoaderBridge.smali",
        output_apk=signed_base,
        keystore_path=keystore_path,
        sdk_dirs=sdk_dirs,
        entry_class=args.entry_class,
    )

    final_apks = [signed_base]
    for split in extra_splits:
        signed_split = dist_dir / f"{split.stem}_signed.apk"
        if split == arm64_split:
            inject_so_into_split_apk(split, so_path, signed_split, keystore_path, sdk_dirs)
        else:
            sign_apk(split, signed_split, keystore_path, sdk_dirs)
        final_apks.append(signed_split)

    if not args.skip_install:
        install_apks(adb_base, final_apks, args.package, args.offsets)
        print(f"Installed repackaged package {args.package} ({len(final_apks)} APK(s))")
    else:
        print(f"Signed APKs ready in {dist_dir}: {[p.name for p in final_apks]}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"[repack_pipeline] error: {exc}", file=sys.stderr)
        raise SystemExit(1)

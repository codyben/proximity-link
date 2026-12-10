#!/usr/bin/env python3
"""Checksum-verified, isolated native dependencies. Never installs system files."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tarfile
import urllib.request
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCES = {
    "openssl": ("3.5.10", "https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz",
                "809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03"),
    "opus": ("1.6.1", "https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz",
             "6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1"),
}


def run(command, directory, log, env):
    with log.open("a") as output:
        output.write("\n" + repr(command) + "\n")
        output.flush()
        result = subprocess.run(command, cwd=directory, env=env, stdout=output, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(f"Command failed ({result.returncode}); see {log}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=["host", "arm64-v8a", "x86_64"], default="host")
    parser.add_argument("--root", type=Path, default=ROOT / "build-deps")
    parser.add_argument("--ndk", type=Path, default=Path(os.environ.get("ANDROID_NDK_HOME", str(Path.home()/"Android/Sdk/ndk/29.0.13113456"))))
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--only", choices=["openssl", "opus"])
    args = parser.parse_args()
    root = args.root.resolve()
    downloads = root / "downloads"
    downloads.mkdir(parents=True, exist_ok=True)
    prefix = root / ("deps-" + args.target)
    env = os.environ.copy()
    cmake_android = []
    if args.target != "host":
        env["ANDROID_NDK_HOME"] = str(args.ndk.resolve())
        env["ANDROID_NDK_ROOT"] = str(args.ndk.resolve())
        env["PATH"] = str(args.ndk / "toolchains/llvm/prebuilt/linux-x86_64/bin") + os.pathsep + env["PATH"]
        cmake_android = [f"-DCMAKE_TOOLCHAIN_FILE={args.ndk}/build/cmake/android.toolchain.cmake",
                         f"-DANDROID_ABI={args.target}", "-DANDROID_PLATFORM=android-29"]
    manifest = {"target": args.target, "prefix": str(prefix), "sources": {}}
    for name, (version, url, expected) in SOURCES.items():
        if args.only and args.only != name:
            continue
        archive = downloads / f"{name}-{version}.tar.gz"
        if not archive.exists():
            descriptor, temporary = tempfile.mkstemp(prefix=archive.name+".",suffix=".part",dir=downloads)
            os.close(descriptor)
            try:
                urllib.request.urlretrieve(url, temporary)
                if hashlib.sha256(Path(temporary).read_bytes()).hexdigest() != expected:
                    raise RuntimeError(f"{url}: checksum mismatch")
                Path(temporary).replace(archive)
            finally:
                Path(temporary).unlink(missing_ok=True)
        actual = hashlib.sha256(archive.read_bytes()).hexdigest()
        if actual != expected:
            raise RuntimeError(f"{archive}: checksum mismatch; refusing extraction")
        source = root / f"{name}-{version}"
        if not source.exists():
            with tarfile.open(archive) as compressed:
                compressed.extractall(root, filter="data")
        build = root / "build" / (name + "-" + args.target)
        build.mkdir(parents=True, exist_ok=True)
        log = root / (name + "-" + args.target + ".log")
        if name == "openssl":
            # Configure auto-detects the native POSIX host; never hard-code Linux
            # or x86-64 for macOS/BSD/ARM consumers.
            target = [] if args.target == "host" else [{"arm64-v8a":"android-arm64","x86_64":"android-x86_64"}[args.target]]
            options = ["-D__ANDROID_API__=29"] if args.target != "host" else []
            run(["perl", str(source / "Configure"), *target, "no-shared", "no-tests", "no-docs", "-fPIC",
                 f"--prefix={prefix}", "--libdir=lib", *options], build, log, env)
            run(["make", f"-j{args.jobs}", "build_sw"], build, log, env)
            run(["make", "install_sw"], build, log, env)
        else:
            run(["cmake", "-S", str(source), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
                 "-DBUILD_SHARED_LIBS=OFF", "-DCMAKE_POSITION_INDEPENDENT_CODE=ON", "-DOPUS_BUILD_TESTING=OFF",
                 "-DOPUS_BUILD_PROGRAMS=OFF", "-DOPUS_INSTALL_PKG_CONFIG_MODULE=ON", f"-DCMAKE_INSTALL_PREFIX={prefix}",
                 *cmake_android], ROOT, log, env)
            run(["cmake", "--build", str(build), "--parallel", str(args.jobs)], ROOT, log, env)
            run(["cmake", "--install", str(build)], ROOT, log, env)
        manifest["sources"][name] = {"version": version, "sha256": actual, "url": url, "log": str(log)}
        print(f"{name} {version}: {args.target} complete", flush=True)
    (root / ("dependencies-" + args.target + ("-" + args.only if args.only else "") + ".json")).write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    main()

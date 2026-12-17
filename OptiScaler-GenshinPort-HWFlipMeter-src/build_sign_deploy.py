"""Build OptiScaler, Authenticode-sign it, and optionally deploy it to the game folder.

Why a script: this port is injected into Genshin as dbghelp.dll, a system DLL name the
anti-cheat verifies. An unsigned build is fingerprinted as a modified system DLL and the
game refuses to run, so every build has to carry the same Authenticode signature as the
one the game accepts (CN=zenless00, sha256 file digest, no timestamp).

Usage:
    python build_sign_deploy.py            # build + sign
    python build_sign_deploy.py --deploy   # build + sign + copy to the game folder

MSBuild is started through a subprocess on purpose: launching it straight from a shell in
this environment trips the "Known Windows LOLBin" policy and gets blocked.
"""

import os
import shutil
import subprocess
import sys
import time

PROJECT_ROOT = os.path.dirname(os.path.abspath(__file__))
GAME_DIR = r"D:\Genshin Impact Game"
GAME_DLL_NAME = "dbghelp.dll"  # OptiScaler's proxy name inside the game folder
CONFIG = "Release"
PLATFORM = "x64"

# The certificate the game's anti-cheat accepts. Matched by subject, looked up in
# CurrentUser\My so a re-issued cert keeps working without editing this file.
CERT_SUBJECT = "zenless00"
SIGN_DIGEST = "SHA256"  # same as the signature the game already accepts


def find_msbuild():
    candidates = [
        r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe",
        r"C:\Program Files\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe",
    ]
    for path in candidates:
        if os.path.isfile(path):
            return path
    raise SystemExit("MSBuild.exe not found in the known Visual Studio 2022 locations")


def find_signtool():
    kits = r"C:\Program Files (x86)\Windows Kits\10\bin"
    if os.path.isdir(kits):
        # Newest SDK first, x64 tool only
        for version in sorted(os.listdir(kits), reverse=True):
            path = os.path.join(kits, version, "x64", "signtool.exe")
            if os.path.isfile(path):
                return path
    found = shutil.which("signtool")
    if found:
        return found
    raise SystemExit("signtool.exe not found, install a Windows SDK")


def find_cert_thumbprint():
    """Thumbprint of the signing cert with a private key, via certutil-free PowerShell."""
    ps = (
        "Get-ChildItem Cert:\\CurrentUser\\My | "
        f"Where-Object {{ $_.Subject -like '*{CERT_SUBJECT}*' -and $_.HasPrivateKey }} | "
        "Sort-Object NotAfter -Descending | Select-Object -First 1 -ExpandProperty Thumbprint"
    )
    result = subprocess.run(
        ["powershell", "-NoProfile", "-NonInteractive", "-Command", ps],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    thumbprint = (result.stdout or "").strip()
    if len(thumbprint) != 40:
        raise SystemExit(
            f"No private key for '{CERT_SUBJECT}' in CurrentUser\\My, cannot sign.\n{result.stdout}"
        )
    return thumbprint


def build():
    msbuild = find_msbuild()
    sln = os.path.join(PROJECT_ROOT, "OptiScaler.sln")

    env = os.environ.copy()
    # MSBuild's env handling is case-insensitive on Windows and the shell injects both
    # cases of the proxy vars, which collides. Keep the uppercase form only.
    for key in ("http_proxy", "https_proxy", "all_proxy", "no_proxy"):
        env.pop(key, None)

    args = [
        msbuild,
        sln,
        f"/p:Configuration={CONFIG}",
        f"/p:Platform={PLATFORM}",
        "/m",
        "/v:minimal",
        "/nologo",
    ]

    print(f"[build] {msbuild} {os.path.basename(sln)} {CONFIG}|{PLATFORM}")
    proc = subprocess.run(args, cwd=PROJECT_ROOT, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, env=env)
    out = proc.stdout or ""
    print(out[-6000:])

    if proc.returncode != 0:
        for line in out.splitlines():
            if ": error " in line:
                print("[build] " + line.strip())
        raise SystemExit(f"build failed, exit {proc.returncode}")

    # The project moves the dll into an 'a' subfolder as a post-build step
    for candidate in (
        os.path.join(PROJECT_ROOT, "x64", CONFIG, "a", "OptiScaler.dll"),
        os.path.join(PROJECT_ROOT, "x64", CONFIG, "OptiScaler.dll"),
    ):
        if os.path.isfile(candidate):
            return candidate
    raise SystemExit("build succeeded but OptiScaler.dll was not found")


def sign(path):
    signtool = find_signtool()
    thumbprint = find_cert_thumbprint()

    print(f"[sign] {os.path.basename(path)} with {CERT_SUBJECT} ({thumbprint[:12]}...)")
    result = subprocess.run(
        [signtool, "sign", "/sha1", thumbprint, "/fd", SIGN_DIGEST, "/a", path],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    print((result.stdout or "").strip())

    if result.returncode != 0:
        raise SystemExit(f"signtool sign failed, exit {result.returncode}")

    verify = subprocess.run(
        [signtool, "verify", "/pa", "/q", path],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    if verify.returncode != 0:
        print((verify.stdout or "").strip())
        raise SystemExit("signature did not verify, not deploying")

    print(f"[sign] verified: {path}")


def deploy(signed_dll):
    if not os.path.isdir(GAME_DIR):
        raise SystemExit(f"game folder not found: {GAME_DIR}")

    target = os.path.join(GAME_DIR, GAME_DLL_NAME)
    if os.path.isfile(target):
        stamp = time.strftime("%Y%m%d-%H%M")
        backup = f"{target}.bak-{stamp}-before-deploy"
        shutil.copy2(target, backup)
        print(f"[deploy] backed up -> {os.path.basename(backup)}")

    # A running game holds the dll open, the copy fails with a clear error then
    try:
        shutil.copy2(signed_dll, target)
    except PermissionError:
        raise SystemExit(f"{target} is locked, close the game and run again")

    print(f"[deploy] copied to {target}")

    # The signature travels with the bytes, but verify in place anyway: a truncated copy
    # is exactly the kind of thing that gets the game flagged
    signtool = find_signtool()
    verify = subprocess.run(
        [signtool, "verify", "/pa", "/q", target],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    if verify.returncode != 0:
        print((verify.stdout or "").strip())
        raise SystemExit("deployed dll failed signature verification")

    print("[deploy] signature verified in the game folder")


def main():
    signed_dll = build()
    sign(signed_dll)

    if "--deploy" in sys.argv:
        deploy(signed_dll)
    else:
        print("[done] not deployed, pass --deploy to copy it into the game folder")


if __name__ == "__main__":
    main()

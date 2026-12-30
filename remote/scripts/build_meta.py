"""PlatformIO pre-build step: the commit, for the key to tell the cockpit.

Defines REMOTE_COMMIT as its first four characters. The version, which is for
people, is in src/version.h.
"""

import os
import subprocess

Import("env")  # noqa: F821 -- provided by PlatformIO/SCons


def commit():
    if os.environ.get("GITHUB_ACTIONS") == "true" and os.environ.get("GITHUB_SHA"):
        return os.environ["GITHUB_SHA"][:4]
    try:
        out = subprocess.check_output(
            ["git", "rev-parse", "HEAD"],
            cwd=env.subst("$PROJECT_DIR"),  # noqa: F821
            stderr=subprocess.DEVNULL,
            text=True,
        )
        return out.strip()[:4]
    except (OSError, subprocess.CalledProcessError):
        return "????"


env.Append(CPPDEFINES=[("REMOTE_COMMIT", env.StringifyMacro(commit()))])  # noqa: F821

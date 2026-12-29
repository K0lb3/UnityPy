import os
import re
import subprocess
import sys

from setuptools import Extension, find_packages, setup
from setuptools.command.build_ext import build_ext

try:
    from setuptools.command.bdist_wheel import bdist_wheel
except ImportError:
    from wheel.bdist_wheel import bdist_wheel  # type: ignore

INSTALL_DIR = os.path.dirname(os.path.realpath(__file__))
UNITYPYBOOST_DIR = os.path.join(INSTALL_DIR, "UnityPyBoost")

# PyBuffer is used and only got added to the limited api of Py 3.11
ABI3_HEX = "0x030B0000"
ABI3_TAG = "cp311"
PY_LIMITED_API = "CIBUILDWHEEL" in os.environ and sys.version_info.minor >= 11


def _detect_unix_cpp_flag(compiler_cmd: list[str] | None) -> str:
    if not compiler_cmd or not isinstance(compiler_cmd, list) or len(compiler_cmd) < 0:
        return "-std=c++20"
    try:
        res = subprocess.run(
            [compiler_cmd[0], "-v"],
            capture_output=True,
            text=True,
            errors="replace",
            check=False,
        )
    except OSError:
        return "-std=c++20"

    text = f"{res.stdout}\n{res.stderr}"
    match = re.search(r"version\s+(\d+)\.", text)
    if match is None:
        return "-std=c++20"

    major = int(match.group(1))
    return "-std=c++2a" if major < 10 else "-std=c++20"


class BuildExt(build_ext):
    def build_extensions(self):
        cpp_flag: str
        compiler = self.compiler
        # msvc - only ever used c++20, never c++2a
        if compiler.compiler_type == "msvc":
            cpp_flag = "/std:c++20"
        # mingw, gnu & clang
        else:
            cpp_flag = _detect_unix_cpp_flag(getattr(self.compiler, "compiler", None))

        for ext in self.extensions:
            existing_args = list(ext.extra_compile_args or [])
            if not any(arg.startswith(("/std:c++", "-std=c++")) for arg in existing_args):
                existing_args.append(cpp_flag)
            ext.extra_compile_args = existing_args

        build_ext.build_extensions(self)


class bdist_wheel_abi3(bdist_wheel):
    def finalize_options(self) -> None:
        # Request setuptools' limited-API handling when supported.
        if not getattr(self, "py_limited_api", None):
            self.py_limited_api = ABI3_TAG
        super().finalize_options()

    def get_tag(self):
        python, abi, plat = super().get_tag()
        if python.startswith("cp"):
            return ABI3_TAG, "abi3", plat
        return python, abi, plat


setup(
    name="UnityPy",
    packages=find_packages(),
    package_data={"UnityPy": ["resources/lzma.tpk"]},
    ext_modules=[
        Extension(
            "UnityPy.UnityPyBoost",
            [f"UnityPyBoost/{f}" for f in os.listdir(UNITYPYBOOST_DIR) if f.endswith(".cpp")],
            depends=[f"UnityPyBoost/{f}" for f in os.listdir(UNITYPYBOOST_DIR) if f.endswith(".hpp")],
            language="c++",
            include_dirs=[UNITYPYBOOST_DIR],
            py_limited_api=PY_LIMITED_API,
            define_macros=[("Py_LIMITED_API", ABI3_HEX)] if PY_LIMITED_API else [],
        )
    ],
    cmdclass={"build_ext": BuildExt, "bdist_wheel": bdist_wheel_abi3},
)

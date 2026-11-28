# PlatformIO extra script for the vendored esp-tflite-micro (ORB, not upstream).
#
# Reproduces the parts of upstream CMakeLists.txt that library.json cannot express:
#
# 1. INCLUDE_DIRS. They are PREPENDED, not added with "-I" in library.json flags. The
#    Arduino core ships its own prebuilt esp-tflite-micro (1.3.3) and puts its headers,
#    third_party/flatbuffers included, on the global CPPPATH. "-I" flags from library.json
#    are appended behind those, so this library would be compiled against the core's
#    older headers. Prepending makes the vendored 1.4.1 headers win, here and in every
#    file that depends on this library.
# 2. The C++-only options (CMake's $<$<COMPILE_LANGUAGE:CXX>:...> block): -fno-rtti,
#    -fno-exceptions, -fno-threadsafe-statics, -Werror, -Wno-return-type and
#    -Wno-strict-aliasing. -Wstrict-aliasing is C-only for the same reason: CMake turns it
#    on for everything, then off again for C++.
# 3. The per-file -O2 for kernels/esp_nn/depthwise_conv.cc (upstream: "avoid issue of
#    compiler internal error caused in depthwise_conv_float.h").
import os

Import("env")

lib_dir = os.getcwd()   # PlatformIO runs library extra scripts from the library folder

env.Prepend(
    CPPPATH=[
        os.path.join(lib_dir, "third_party", "gemmlowp"),
        os.path.join(lib_dir, "third_party", "flatbuffers", "include"),
        os.path.join(lib_dir, "third_party", "ruy"),
        os.path.join(lib_dir, "third_party", "kissfft"),
    ]
)

env.Append(
    CFLAGS=["-Wstrict-aliasing"],
    CXXFLAGS=[
        "-fno-rtti",
        "-fno-exceptions",
        "-fno-threadsafe-statics",
        "-Werror",
        "-Wno-return-type",
        "-Wno-strict-aliasing",
    ],
)


def _depthwise_conv_o2(env, node):
    return env.Object(node, CCFLAGS=env["CCFLAGS"] + ["-O2"])


env.AddBuildMiddleware(_depthwise_conv_o2, "*/kernels/esp_nn/depthwise_conv.cc")


# The Arduino core links its own prebuilt copy of this library (espressif__esp-tflite-micro, an older
# version) into every firmware. With both on the link line the linker takes objects from
# whichever archive comes first in the group, which was the core's: the first build linked
# the core's 1.3.3 TFLite into wake_word.cpp, and mixed the two esp-nn versions until it
# failed with "multiple definition of esp_nn_conv_s8_esp32s3". This library replaces the
# core's copy, so the core's is dropped from the firmware link.
#
# The filter is applied when the link line is expanded, not by editing LIBS now: every
# library environment is a clone of the global one taken before this script runs, and
# PlatformIO prepends each library's LIBS back into the firmware link, so an edit here does
# not stick (and a pre-link action ran too late for the link command). Nothing else in this
# firmware uses the core's copy; if something did, the link would fail on an undefined
# symbol rather than silently pick a version. The same block is in the esp-nn and
# esp-tflite-micro scripts; whichever runs first installs the filter.
from SCons.Script import DefaultEnvironment

_genv = DefaultEnvironment()
_genv["ORB_DROP_LIBS"] = list(_genv.get("ORB_DROP_LIBS", [])) + ["-lespressif__esp-tflite-micro", "espressif__esp-tflite-micro"]
if "ORB_KEEP_LIBS" not in _genv:
    _genv["ORB_KEEP_LIBS"] = lambda libs, drop: [lib for lib in libs if str(lib) not in drop]
    _flags = _genv["_LIBFLAGS"]
    _hook = "LIBLINKPREFIX, LIBS,"
    if not isinstance(_flags, str) or _hook not in _flags:
        raise RuntimeError("orb_pio_build.py: unexpected _LIBFLAGS %r; cannot drop espressif__esp-tflite-micro" % (_flags,))
    _genv["_LIBFLAGS"] = _flags.replace(_hook, "LIBLINKPREFIX, ORB_KEEP_LIBS(LIBS, ORB_DROP_LIBS),")

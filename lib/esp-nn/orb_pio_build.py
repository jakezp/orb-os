# PlatformIO extra script for the vendored esp-nn (ORB, not upstream).
#
# Upstream CMakeLists.txt has INCLUDE_DIRS "include" "src/common". "include" is this
# library's includeDir; "src/common" is PREPENDED here rather than given as "-I" in
# library.json, because the Arduino core ships its own prebuilt esp-nn (1.1.0) and puts
# its include/ and src/common/ on the global CPPPATH. An appended "-I" would sit behind
# those and this library would compile against the older common_functions.h.
import os

Import("env")

env.Prepend(CPPPATH=[os.path.join(os.getcwd(), "src", "common")])


# The Arduino core links its own prebuilt copy of this library (espressif__esp-nn, an older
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
_genv["ORB_DROP_LIBS"] = list(_genv.get("ORB_DROP_LIBS", [])) + ["-lespressif__esp-nn", "espressif__esp-nn"]
if "ORB_KEEP_LIBS" not in _genv:
    _genv["ORB_KEEP_LIBS"] = lambda libs, drop: [lib for lib in libs if str(lib) not in drop]
    _flags = _genv["_LIBFLAGS"]
    _hook = "LIBLINKPREFIX, LIBS,"
    if not isinstance(_flags, str) or _hook not in _flags:
        raise RuntimeError("orb_pio_build.py: unexpected _LIBFLAGS %r; cannot drop espressif__esp-nn" % (_flags,))
    _genv["_LIBFLAGS"] = _flags.replace(_hook, "LIBLINKPREFIX, ORB_KEEP_LIBS(LIBS, ORB_DROP_LIBS),")

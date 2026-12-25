#!/usr/bin/env python3
"""Offline OpenHarmony recipe regressions; never download, compile or need the SDK."""
from __future__ import annotations

from contextlib import ExitStack, redirect_stdout
import importlib.util
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]


def load(name, file):
    """Import a production script whose file name is not a module name."""
    spec = importlib.util.spec_from_file_location(name, ROOT / 'Tools~/FFmpeg' / file)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


BUILD = load('ffmpeg_openharmony_build', 'build.py')
AUDIT = load('ffmpeg_openharmony_audit', 'verify-artifacts.py')
TARGET = 'ohos-arm64'
TRIPLE = 'aarch64-linux-ohos'
HEADER = """
/**
 * @brief Creates a decoder.
 * @since 9
 */
OH_AVCodec *OH_VideoDecoder_CreateByName(const char *name) __attribute__((__availability__(ohos, introduced=9.0.0)));

/**
 * @brief The key of the stride.
 * @since 12
 */
extern const char *OH_MD_KEY_VIDEO_STRIDE;

/**
 * @brief Queries an input buffer.
 * @since 20
 */
OH_AVErrCode OH_VideoDecoder_QueryInputBuffer(struct OH_AVCodec *codec)
__attribute__((__availability__(ohos, introduced=20.0.0)));
"""


class OpenHarmonyBuildTests(unittest.TestCase):
    """Verify the toolchain selection, FFmpeg recipe, API check and Unity staging."""

    def setUp(self):
        """Create an SDK skeleton with inert compiler files."""
        self.temporary = tempfile.TemporaryDirectory(prefix='ffmpeg-ohos-recipe-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name).resolve()
        self.ndk = self.root / 'native'
        for directory in ('llvm/bin', 'llvm/lib/' + TRIPLE, 'llvm/lib/clang/15.0.4/lib/' + TRIPLE, 'sysroot/usr/include'):
            (self.ndk / directory).mkdir(parents=True)
        (self.ndk / 'oh-uni-package.json').write_text('{"apiVersion": "26", "version": "26.0.1.130"}')
        (self.ndk / 'sysroot/usr/include/native.h').write_text(HEADER)
        for name in ('clang_rt.crtbegin.o', 'clang_rt.crtend.o', 'libclang_rt.builtins.a'):
            (self.ndk / 'llvm/lib/clang/15.0.4/lib' / TRIPLE / name).write_text(name)
        self.foreign = self.root / 'host-llvm'
        for directory in (self.ndk / 'llvm/bin', self.foreign / 'bin'):
            directory.mkdir(parents=True, exist_ok=True)
            for tool in ('clang', 'clang++', 'llvm-ar', 'llvm-ranlib', 'cmake', 'ninja'):
                (directory / tool).touch(mode=0o755)
        (self.root / 'resource/include').mkdir(parents=True)
        (self.root / 'resource/include/arm_neon.h').write_text('host')
        self.predefined = '#define __OHOS__ 1'
        self.imports = 'OH_VideoDecoder_CreateByName\nOH_MD_KEY_VIDEO_STRIDE@LIBOH\nmemcpy'
        self.stack = ExitStack()
        self.addCleanup(self.stack.close)
        self.stack.enter_context(patch.object(BUILD, 'CACHE', self.root / 'cache'))
        self.stack.enter_context(patch.object(BUILD, 'OUTPUT', self.root / 'assets'))
        self.stack.enter_context(patch.object(BUILD, 'HOST', 'Linux'))
        self.stack.enter_context(patch.object(BUILD, 'command', side_effect=self.command))
        self.stack.enter_context(patch.dict(os.environ, {'OHOS_NDK_HOME': str(self.ndk), 'PATH': ''}, clear=True))

    def command(self, arguments, **_):
        """Answer the compiler and symbol queries of the recipe."""
        arguments = [str(argument) for argument in arguments]
        if '--version' in arguments:
            return 'clang version 18.1.3\nTarget: ' + TRIPLE
        if '-print-resource-dir' in arguments:
            return str(self.root / 'resource')
        return self.imports if 'llvm-nm' in arguments[0] else self.predefined

    def selected(self):
        """Return the recipe for the fixture SDK."""
        selected, reason = BUILD.toolchain(TARGET)
        self.assertIsNone(reason)
        return selected

    def flag(self, name):
        """Return the values of one configure option."""
        return [arg.split('=', 1)[1] for arg in self.selected()[0] if arg.startswith('--' + name + '=')]

    def test_target_registration_and_destination(self):
        """OpenHarmony is a separate target beside Android."""
        self.assertIn(TARGET, BUILD.TARGETS)
        self.assertIn(TARGET, AUDIT.TARGET_IMPORTERS)
        self.assertEqual(BUILD.destination_for(TARGET), BUILD.OUTPUT / 'OpenHarmony/arm64-v8a')

    def test_recipe_uses_ohcodec_without_android_or_vulkan(self):
        """The android OS entry supplies the naming rules only."""
        args, paths = self.selected()
        for option in ('--target-os=android', '--arch=aarch64', '--enable-ohcodec', '--sysroot=' + str(self.ndk / 'sysroot')):
            self.assertIn(option, args)
        self.assertFalse(any('jni' in arg or 'mediacodec' in arg or 'vulkan' in arg.lower() for arg in args))
        self.assertEqual(paths, [self.ndk / 'llvm/bin'])

    def test_bundled_llvm_needs_only_target_and_libraries(self):
        """The NDK's own clang finds compiler-rt and the libc++ headers by itself."""
        self.assertEqual(self.flag('cc'), ['clang --target=' + TRIPLE + ' -D__MUSL__'])
        self.assertEqual(self.flag('cxx'), ['clang++ --target=' + TRIPLE + ' -D__MUSL__'])
        BUILD.prepare_ohos_resource_directory()
        self.assertFalse((self.root / 'cache').exists())

    def test_foreign_llvm_uses_the_target_runtimes(self):
        """A host clang keeps its builtin headers and gets the NDK's libraries."""
        with patch.dict(os.environ, {'OHOS_LLVM_HOME': str(self.foreign)}):
            args, paths = self.selected()
            tools = BUILD.ohos_tools()
            self.assertFalse(tools['resource'].exists(), 'a probe must not write')
            BUILD.prepare_ohos_resource_directory()
        self.assertEqual(paths, [self.foreign / 'bin'])
        compiler = next(arg for arg in args if arg.startswith('--cxx='))
        self.assertIn('-resource-dir=' + str(tools['resource']), compiler)
        self.assertIn('-stdlib++-isystem ' + str(self.ndk / 'llvm/include/libcxx-ohos/include/c++/v1'), compiler)
        self.assertEqual((tools['resource'] / 'include/arm_neon.h').read_text(), 'host')
        self.assertEqual({file.name for file in (tools['resource'] / 'lib' / TRIPLE).iterdir()},
                         {'clang_rt.crtbegin.o', 'clang_rt.crtend.o', 'libclang_rt.builtins.a'})

    def test_unusable_toolchains_are_explained(self):
        """Each missing part names the variable that supplies it."""
        self.predefined = '#define __linux__ 1'
        self.assertIn('LLVM 17', BUILD.toolchain(TARGET)[1])
        (self.ndk / 'llvm/bin/clang').unlink()
        self.assertIn('OHOS_LLVM_HOME', BUILD.toolchain(TARGET)[1])
        with patch.dict(os.environ, {'OHOS_NDK_HOME': str(self.root / 'missing')}):
            self.assertIn('OHOS_NDK_HOME', BUILD.toolchain(TARGET)[1])

    def test_static_cpp_runtime(self):
        """libc++ comes from the NDK as archives, never as libc++_shared.so."""
        self.assertEqual(BUILD.x265_runtime_libraries(TARGET, {}),
                         ['-L' + str(self.ndk / 'llvm/lib' / TRIPLE), '-l:libc++_static.a', '-l:libc++abi.a', '-l:libunwind.a', '-lm'])

    def test_bridge_plan_describes_the_target_explicitly(self):
        """The bridge uses the FFmpeg compiler without the NDK's CMake toolchain file."""
        options = types.SimpleNamespace(jobs=2, unity_plugin_api=None)
        args = BUILD.bridge_plan(TARGET, self.root / 'prefix', options)['args']
        for argument in (str(BUILD.HERE / 'Native/OpenHarmony'), '-DCMAKE_CXX_COMPILER=' + str(self.ndk / 'llvm/bin/clang++'),
                         '-DCMAKE_RANLIB=' + str(self.ndk / 'llvm/bin/llvm-ranlib'),
                         '-DAVUTIL_LIBRARY=' + str(self.root / 'prefix/lib/libavutil.so')):
            self.assertIn(argument, args)
        self.assertFalse(any('TOOLCHAIN_FILE' in argument for argument in args))
        linker = next(argument for argument in args if argument.startswith('-DCMAKE_SHARED_LINKER_FLAGS='))
        self.assertIn('-static-libstdc++', linker)
        self.assertIn('-Wl,--exclude-libs,ALL', linker)

    def configuration(self, omitted=None):
        """Write generated headers with the hardware codecs of this target."""
        work = Path(tempfile.mkdtemp(dir=self.root))
        names = ['OHCODEC', 'H264_OH_DECODER', 'HEVC_OH_DECODER', 'H264_OH_ENCODER', 'HEVC_OH_ENCODER']
        (work / 'config.h').write_text(''.join(f'#define CONFIG_{name} {int(name != omitted)}\n' for name in names))
        (work / 'config_components.h').write_text('')
        return work, names

    def test_hardware_codecs_are_mandatory(self):
        """Configure must not drop any of the four codecs silently."""
        work, names = self.configuration()
        self.assertEqual(BUILD.verify_hardware_configuration(TARGET, work), names)
        for name in names:
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, name):
                BUILD.verify_hardware_configuration(TARGET, self.configuration(name)[0])

    def test_recording_profile_differs_from_android_only_in_hardware(self):
        """Both mobile targets ship the same software encoders and containers."""
        ohos, android = BUILD.recording_configuration(TARGET), BUILD.recording_configuration('android-arm64')
        self.assertEqual(ohos[1], android[1])
        self.assertEqual(set(ohos[0]) - set(android[0]), {'h264_oh', 'hevc_oh'})
        self.assertTrue(all(name.endswith('_mediacodec') for name in set(android[0]) - set(ohos[0])))

    def test_system_symbols_are_checked_against_the_headers(self):
        """The record holds the API level of every imported SDK symbol."""
        record = BUILD.ohos_provenance([Path('libavcodec.so')])
        self.assertEqual(record['systemSymbols'], {'OH_MD_KEY_VIDEO_STRIDE': 12, 'OH_VideoDecoder_CreateByName': 9})
        self.assertEqual((record['sdkApi'], record['minimumApi']), (26, 13))
        for name in ('OH_VideoDecoder_QueryInputBuffer', 'OH_Undocumented'):
            self.imports = name
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, name):
                BUILD.ohos_provenance([Path('libavcodec.so')])

    def test_importer_disables_every_platform(self):
        """Unity would reject an OpenHarmony entry, so the metadata names no Player platform."""
        for name in ('libavcodec.so', 'libFFmpegUnityBridge.so'):
            file = BUILD.destination_for(TARGET) / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.touch()
            BUILD.write_meta(file, TARGET)
            text = Path(str(file) + '.meta').read_text()
            self.assertNotIn('enabled: 1', text)
            self.assertNotIn('None', text)
            self.assertNotIn('OpenHarmony', text)
            AUDIT.verify_importer(file, TARGET)

    def test_other_importers_are_unchanged(self):
        """The optional Player entry keeps the committed text of the Android importer."""
        committed = ROOT / 'Native/Android/arm64-v8a/libavcodec.so.meta'
        file = BUILD.destination_for('android-arm64') / 'libavcodec.so'
        file.parent.mkdir(parents=True)
        meta = Path(str(file) + '.meta')
        meta.write_text(committed.read_text())
        BUILD.write_meta(file, 'android-arm64')
        self.assertEqual(meta.read_text(), committed.read_text())


if __name__ == '__main__':
    unittest.main()

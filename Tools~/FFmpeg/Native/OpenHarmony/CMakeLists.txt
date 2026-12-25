cmake_minimum_required(VERSION 3.20)
project(FFmpegUnityBridgeOpenHarmony LANGUAGES C CXX)

# FFmpegUnityBridge for OpenHarmony (ohos-arm64). A project of its own: the
# committed bridges of the other targets are tied to the exact bytes of the
# sources in the parent directory, which are compiled here without changes.
#
# Variables for a cross build:
#   CMAKE_SYSTEM_NAME           "Linux" or, with ohos.toolchain.cmake, "OHOS"
#   CMAKE_CXX_COMPILER          clang 16 or newer. CMAKE_CXX_FLAGS selects
#                               --target=aarch64-linux-ohos, which predefines
#                               __OHOS__, and adds -D__MUSL__
#   CMAKE_SYSROOT               <OHOS_NDK_HOME>/sysroot
#   FFMPEG_ROOT                 FFmpeg prefix, or AVUTIL_INCLUDE_DIR and
#                               AVUTIL_LIBRARY instead
#   CMAKE_SHARED_LINKER_FLAGS   lld, compiler-rt, -static-libstdc++ and
#                               -z max-page-size as for the FFmpeg libraries
# The Vulkan headers come from the sysroot, because only those declare
# VK_OHOS_external_memory. Every linked symbol exists at API 13.
#
# Host test instead of the library, without a device (Linux, clang):
#   FFU_OHOS_NDK_HEADERS        <OHOS_NDK_HOME>/sysroot/usr/include
set(FFMPEG_ROOT "" CACHE PATH "Installed FFmpeg prefix (matching FFmpeg.AutoGen ABI)")
set(FFU_OHOS_NDK_HEADERS "" CACHE PATH "OpenHarmony sysroot/usr/include; builds the host test instead of the library")
get_filename_component(FFU_SHARED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(UNITY_PLUGIN_API "${FFU_SHARED_DIR}/Unity" CACHE PATH "Unity native plug-in headers")
find_path(AVUTIL_INCLUDE_DIR libavutil/frame.h HINTS "${FFMPEG_ROOT}/include" REQUIRED)
find_library(AVUTIL_LIBRARY NAMES avutil HINTS "${FFMPEG_ROOT}/lib" REQUIRED)

if(FFU_OHOS_NDK_HEADERS)
  # Only the API headers are linked in; the sysroot's libc headers must stay out.
  set(FFU_TEST_HEADERS "${CMAKE_CURRENT_BINARY_DIR}/ohos-headers")
  file(MAKE_DIRECTORY "${FFU_TEST_HEADERS}")
  foreach(directory hilog info multimedia native_buffer native_image native_window vk_video vulkan)
    file(CREATE_LINK "${FFU_OHOS_NDK_HEADERS}/${directory}" "${FFU_TEST_HEADERS}/${directory}" SYMBOLIC)
  endforeach()
  find_package(Threads REQUIRED)
  add_executable(FFmpegUnityOpenHarmonyBridge "${FFU_SHARED_DIR}/tests/OpenHarmonyBridge.cpp")
  target_compile_features(FFmpegUnityOpenHarmonyBridge PRIVATE cxx_std_17)
  target_compile_definitions(FFmpegUnityOpenHarmonyBridge PRIVATE __OHOS__ VK_USE_PLATFORM_OHOS)
  target_include_directories(FFmpegUnityOpenHarmonyBridge PRIVATE "${UNITY_PLUGIN_API}" "${AVUTIL_INCLUDE_DIR}" "${FFU_TEST_HEADERS}")
  target_link_libraries(FFmpegUnityOpenHarmonyBridge PRIVATE "${AVUTIL_LIBRARY}" Threads::Threads)
  return()
endif()

add_library(FFmpegUnityBridge SHARED
  "${FFU_SHARED_DIR}/Bridge.cpp"
  "${FFU_SHARED_DIR}/VulkanPortable.cpp"
  OpenHarmonyPlatform.cpp
  OpenHarmonyVulkan.cpp
  OpenHarmonyCodec.cpp
  VulkanExternalImage.cpp)
target_compile_features(FFmpegUnityBridge PRIVATE cxx_std_17)
target_compile_definitions(FFmpegUnityBridge PRIVATE VK_USE_PLATFORM_OHOS)
target_include_directories(FFmpegUnityBridge PRIVATE "${UNITY_PLUGIN_API}" "${AVUTIL_INCLUDE_DIR}")
target_link_libraries(FFmpegUnityBridge PRIVATE "${AVUTIL_LIBRARY}"
  native_image native_buffer native_window native_media_core hilog_ndk.z)
# The application loads every library from one directory; no search path is needed.
set_target_properties(FFmpegUnityBridge PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES
  BUILD_WITH_INSTALL_RPATH YES)
install(TARGETS FFmpegUnityBridge LIBRARY DESTINATION lib)

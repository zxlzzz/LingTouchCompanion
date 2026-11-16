# 鸿蒙 Node-API 库 libentry.so：把核心（core + perception + agent）编进来。
cmake_minimum_required(VERSION 3.16)
project(lingtouch_harmony LANGUAGES C CXX)

# 仓库根 = 本目录往上 6 层（apps/harmony/entry/src/main/cpp），随仓库一起移动
get_filename_component(LINGTOUCH_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../.." ABSOLUTE)

# 备选取流路径：usbManager.getFileDescriptor + libusb_wrap_sys_device（没人测过）。
# libusb 的 Linux 后端在鸿蒙 NDK 下若编不过，把这里改成 OFF，主路径（usbSubmitTransfer）不受影响。
option(LINGTOUCH_HARMONY_LIBUSB "Build the getFileDescriptor + libusb alternative" ON)

set(LINGTOUCH_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LINGTOUCH_WITH_LIBUSB ${LINGTOUCH_HARMONY_LIBUSB} CACHE BOOL "" FORCE)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_subdirectory("${LINGTOUCH_ROOT}/core" "${CMAKE_CURRENT_BINARY_DIR}/lingtouch_core")

# travel/pr9 contains the DepthReview implementation and types from PR #9
# (988e7df8e750483dae9b1bb0d655326f9039924c), with adaptations for this app.
# Compile that vision code in a separate namespace from the find core.
set(VISION_ROOT "${LINGTOUCH_ROOT}/perception/vision")
set(VISION_CONFIG "${VISION_ROOT}/core/config/lingtouch_defaults.conf")
file(READ "${VISION_CONFIG}" LINGTOUCH_DEFAULT_CONFIG_TEXT)
configure_file("${VISION_ROOT}/core/src/default_config.inc.in"
  "${CMAKE_CURRENT_BINARY_DIR}/travel_config/default_config.inc" @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${VISION_CONFIG}")
add_library(harmony_travel STATIC
  travel/travel_depth.cpp
  travel/pr9/depth_review.cpp
  "${VISION_ROOT}/core/src/config.cpp"
  "${VISION_ROOT}/core/src/tactile_legacy.cpp"
  "${VISION_ROOT}/native/src/depth_geometry.cpp"
  "${VISION_ROOT}/native/src/ground_fit.cpp")
target_include_directories(harmony_travel PRIVATE
  travel/pr9/include "${VISION_ROOT}/core/include" "${VISION_ROOT}/native/include"
  "${CMAKE_CURRENT_BINARY_DIR}/travel_config")
target_compile_definitions(harmony_travel PRIVATE lingtouch=lingtouch_travel_vision)
# DevEco Run uses Debug. Keep symbols while optimizing the realtime travel loop.
target_compile_options(harmony_travel PRIVATE $<$<CONFIG:Debug>:-O2>)
set_target_properties(harmony_travel PROPERTIES POSITION_INDEPENDENT_CODE ON)
lingtouch_target_defaults(harmony_travel)

add_library(entry SHARED napi_init.cpp)
target_link_libraries(entry PUBLIC libace_napi.z.so lingtouch_engine PRIVATE harmony_travel)
if(LINGTOUCH_HARMONY_LIBUSB)
  set(CS30_NATIVE_SOURCE "${VISION_ROOT}/native/cs30_libusb")
  target_compile_definitions(entry PRIVATE LINGTOUCH_HARMONY_LIBUSB=1 LINGTOUCH_CS30_RGBD_ENGINE=1)
  target_sources(entry PRIVATE "${CS30_NATIVE_SOURCE}/src/cs30_libusb_source.cpp")
  target_include_directories(entry PRIVATE "${CS30_NATIVE_SOURCE}/include")
  target_link_libraries(entry PRIVATE usb-1.0)
endif()
lingtouch_target_defaults(entry)

# Built by core and by the PC demo through core.
add_library(lingtouch_imu_depth STATIC src/imu_depth.cpp)
target_include_directories(lingtouch_imu_depth PUBLIC include)
target_compile_features(lingtouch_imu_depth PUBLIC cxx_std_17)
target_link_libraries(lingtouch_imu_depth PUBLIC lingtouch_perception)
lingtouch_target_defaults(lingtouch_imu_depth)

if(LINGTOUCH_BUILD_TESTS)
  add_executable(imu_depth_cli tools/imu_depth_cli.cpp)
  target_link_libraries(imu_depth_cli PRIVATE lingtouch_imu_depth)
  lingtouch_target_defaults(imu_depth_cli)
endif()

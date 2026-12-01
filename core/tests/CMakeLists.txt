# 核心的主机测试（云端和本机都能跑）。
function(lingtouch_add_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE lingtouch_engine)
  target_include_directories(${name} PRIVATE "${LINGTOUCH_ROOT}/core/tests")
  target_compile_definitions(${name} PRIVATE LINGTOUCH_SOURCE_ROOT="${LINGTOUCH_ROOT}")
  lingtouch_target_defaults(${name})
  add_test(NAME ${name} COMMAND ${name})
endfunction()

lingtouch_add_test(test_tactile_legacy test_tactile_legacy.cpp)
lingtouch_add_test(test_tactile_pcb12 test_tactile_pcb12.cpp)
lingtouch_add_test(test_interfaces test_interfaces.cpp)
lingtouch_add_test(test_agent test_agent.cpp)
lingtouch_add_test(test_session test_session.cpp)
set_tests_properties(test_session PROPERTIES TIMEOUT 20)
lingtouch_add_test(test_interaction test_interaction.cpp)
add_executable(speech_smoke "${LINGTOUCH_ROOT}/agent/native/tools/speech_smoke.cpp")
target_link_libraries(speech_smoke PRIVATE lingtouch_engine)
lingtouch_target_defaults(speech_smoke)
add_executable(speech_roundtrip "${LINGTOUCH_ROOT}/agent/native/tools/speech_roundtrip.cpp")
target_link_libraries(speech_roundtrip PRIVATE lingtouch_engine)
lingtouch_target_defaults(speech_roundtrip)
lingtouch_add_test(test_config test_config.cpp)
lingtouch_add_test(test_wit_ble_imu test_wit_ble_imu.cpp)
# 相机驱动的平台部分（apps/ 下的适配器与 USB 传输）在主机上用模拟 USB 测
lingtouch_add_test(test_cs30_sensor_adapter test_cs30_sensor_adapter.cpp
  "${LINGTOUCH_ROOT}/apps/android/app/src/main/cpp/cs30_sensor_adapter.cpp"
  "${LINGTOUCH_ROOT}/apps/harmony/entry/src/main/cpp/cs30_sensor_adapter.cpp"
  "${LINGTOUCH_ROOT}/apps/harmony/entry/src/main/cpp/harmony_usb_transport.cpp")
lingtouch_add_test(test_android_usb_transport test_android_usb_transport.cpp
  "${LINGTOUCH_ROOT}/apps/android/app/src/main/cpp/android_usb_transport.cpp")
target_include_directories(test_android_usb_transport PRIVATE
  "${LINGTOUCH_ROOT}/perception/native/third_party/libusb/libusb")
lingtouch_add_test(test_harmony_fd_usb_transport test_harmony_fd_usb_transport.cpp
  "${LINGTOUCH_ROOT}/apps/harmony/entry/src/main/cpp/harmony_fd_usb_transport.cpp"
  "${LINGTOUCH_ROOT}/apps/harmony/entry/src/main/cpp/harmony_usb_transport.cpp")
target_include_directories(test_harmony_fd_usb_transport PRIVATE
  "${LINGTOUCH_ROOT}/perception/native/third_party/libusb/libusb")

# 已提交的测试向量必须仍与 frame_converter.py 一致（需要 Python 和 numpy；缺 numpy 时跳过）
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME legacy_vectors_up_to_date
           COMMAND ${Python3_EXECUTABLE} "${LINGTOUCH_ROOT}/core/tools/gen_legacy_vectors.py" --check)
  set_tests_properties(legacy_vectors_up_to_date PROPERTIES SKIP_RETURN_CODE 77)
endif()

# 新板向量必须仍与 hardware/tools/pcb1_2_player.html 的表一致（需要 Node.js；没有就不测）
find_program(LINGTOUCH_NODE node)
if(LINGTOUCH_NODE)
  add_test(NAME pcb12_vectors_up_to_date
           COMMAND ${LINGTOUCH_NODE} "${LINGTOUCH_ROOT}/core/tools/gen_pcb12_vectors.mjs" --check)
endif()

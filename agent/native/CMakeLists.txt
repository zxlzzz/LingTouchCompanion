# 离线句式 Agent。语音后端与模型独立配置，不引入网络解析服务。
add_library(lingtouch_agent STATIC src/agent.cpp src/speech.cpp src/wake.cpp)
target_include_directories(lingtouch_agent PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(lingtouch_agent PUBLIC lingtouch_base ${CMAKE_DL_LIBS})
lingtouch_target_defaults(lingtouch_agent)

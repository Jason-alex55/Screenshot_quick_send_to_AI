set(CMAKE_AUTOMOC ON)

find_package(Qt${QT_VERSION_MAJOR} CONFIG REQUIRED Core Gui)

add_executable(aishot-ai-selftest
  ai_coordinator_selftest.cpp
  ${CMAKE_SOURCE_DIR}/src/ai/provideradapter.h
  ${CMAKE_SOURCE_DIR}/src/ai/provideradapter.cpp
  ${CMAKE_SOURCE_DIR}/src/ai/mockprovideradapter.h
  ${CMAKE_SOURCE_DIR}/src/ai/mockprovideradapter.cpp
  ${CMAKE_SOURCE_DIR}/src/ai/captureaicoordinator.h
  ${CMAKE_SOURCE_DIR}/src/ai/captureaicoordinator.cpp)

target_include_directories(aishot-ai-selftest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(aishot-ai-selftest PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)

add_custom_command(TARGET aishot-ai-selftest POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Core>"
          "$<TARGET_FILE_DIR:aishot-ai-selftest>"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Gui>"
          "$<TARGET_FILE_DIR:aishot-ai-selftest>")

add_test(NAME aishot-ai-selftest COMMAND aishot-ai-selftest)

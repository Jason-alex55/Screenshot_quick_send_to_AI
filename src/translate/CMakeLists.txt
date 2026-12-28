# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 AIShot Contributors
#
# Local OCR and in-place translation.
#
# The ML runtime is not vendored in this repository (the DLLs alone are ~90 MB
# and the models ~340 MB): AISHOT_DEPS_DIR points at a folder that holds the
# ONNX Runtime / CTranslate2 / SentencePiece headers and import libraries. The
# layout, how the folder is assembled and where the models are installed is
# described in src/translate/README.md. Nothing here touches the network at
# build or run time once those files are in place.

set(AISHOT_DEPS_DIR "$ENV{AISHOT_DEPS_DIR}" CACHE PATH
    "Folder holding onnxruntime, ctranslate2, sentencepiece headers and libs")

if(NOT AISHOT_DEPS_DIR OR NOT EXISTS "${AISHOT_DEPS_DIR}/ort-headed")
  get_filename_component(_aishot_default_deps "${CMAKE_SOURCE_DIR}/../AI_shot_deps" ABSOLUTE)
  if(EXISTS "${_aishot_default_deps}/ort-headed")
    set(AISHOT_DEPS_DIR "${_aishot_default_deps}")
  endif()
endif()

set(_ort_dir "${AISHOT_DEPS_DIR}/ort-headed")
set(_ort_include "${_ort_dir}/include")
set(_ort_lib "${_ort_dir}/onnxruntime.lib")
set(_ort_dll "${_ort_dir}/onnxruntime/capi/onnxruntime.dll")
set(_ct2_include "${AISHOT_DEPS_DIR}/ct2-src/include")
set(_ct2_lib "${AISHOT_DEPS_DIR}/ct2-import/ctranslate2.lib")
set(_ct2_dll "${AISHOT_DEPS_DIR}/ct2/ctranslate2/ctranslate2.dll")
set(_ct2_omp "${AISHOT_DEPS_DIR}/ct2/ctranslate2/libiomp5md.dll")
set(_sp_include "${AISHOT_DEPS_DIR}/sp199/sentencepiece/src")
set(_sp_lib "${AISHOT_DEPS_DIR}/sp-build/src/Release/sentencepiece.lib")

foreach(_required "${_ort_lib}" "${_ort_dll}" "${_ct2_lib}" "${_ct2_dll}"
                  "${_ct2_omp}" "${_sp_lib}")
  if(NOT EXISTS "${_required}")
    message(FATAL_ERROR
      "AIShot 本地 OCR/翻译依赖缺失：${_required}\n"
      "请按 src/translate/README.md 准备依赖目录，或通过 -DAISHOT_DEPS_DIR=<目录> "
      "或环境变量 AISHOT_DEPS_DIR 指向它。")
  endif()
endforeach()
if(NOT EXISTS "${_ort_include}/onnxruntime_cxx_api.h" OR
   NOT EXISTS "${_ct2_include}/ctranslate2/translator.h" OR
   NOT EXISTS "${_sp_include}/sentencepiece_processor.h")
  message(FATAL_ERROR
    "AIShot 本地 OCR/翻译依赖目录 ${AISHOT_DEPS_DIR} 不完整（缺少头文件），"
    "详见 src/translate/README.md。")
endif()

message(STATUS "AIShot local translation: ONNX Runtime=${_ort_dir} CT2=${AISHOT_DEPS_DIR}")
target_include_directories(
  flameshot PRIVATE "${_ort_include}" "${_ct2_include}" "${_sp_include}"
                    "${AISHOT_DEPS_DIR}/ct2-src/third_party/spdlog/include")
target_link_libraries(flameshot "${_ort_lib}" "${_ct2_lib}" "${_sp_lib}")
if(WIN32)
  # The runtime DLL is delivered as a downloadable component ("本地翻译基础组件"),
  # so the executable must still start when it is absent. The delay-load hook in
  # ct2delayload.cpp loads it from <modelsRoot>/runtime on first use.
  target_link_options(flameshot PRIVATE "/DELAYLOAD:ctranslate2.dll")
  target_link_libraries(flameshot delayimp)
endif()
# A custom target rather than POST_BUILD: this directory does not own the
# flameshot target, so a POST_BUILD on it is refused.
set(_runtime_dlls "${_ort_dll}" "${_ct2_dll}" "${_ct2_omp}")
add_custom_target(aishot_translate_runtime ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:flameshot>"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_runtime_dlls}
          "$<TARGET_FILE_DIR:flameshot>"
  COMMENT "Copying ONNX Runtime / CTranslate2 DLLs next to AIShot.exe"
  VERBATIM)

target_sources(
  flameshot
  PRIVATE ocrtypes.h
          ocrpreprocess.h
          ocrpreprocess.cpp
          ocrengine.h
          ocrengine.cpp
          textanalysis.h
          textanalysis.cpp
          translationpolicy.h
          translationpolicy.cpp
          mtengine.h
          mtengine.cpp
          modelruntime.h
          modelruntime.cpp
          ct2delayload.cpp
          componentstore.h
          componentstore.cpp
          backgroundfill.h
          backgroundfill.cpp
          translationlayout.h
          translationlayout.cpp
          deepseekengine.h
          deepseekengine.cpp
          translateservice.h
          translateservice.cpp
          inlinetranslator.h
          inlinetranslator.cpp
          ocrtextpanel.h
          ocrtextpanel.cpp
          translateconfigwidget.h
          translateconfigwidget.cpp
          translatetest.h
          translatetest.cpp
          translateflowtest.h
          translateflowtest.cpp
          componentdownloadtest.h
          componentdownloadtest.cpp)

# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.23)
file(READ "${FIELDS}" manifest)
file(RELATIVE_PATH relative "${DIR}" "${ROOT}")
if(NOT relative)
  set(relative ".")
endif()
file(RELATIVE_PATH artifact "${BUILD}" "${DIR}/${NAME}")
string(APPEND manifest "relative=${relative}\nabsolute=${ROOT}\nartifact=${artifact}\n")
string(REPLACE "\\" "\\\\" manifest "${manifest}")
string(REPLACE "\"" "\\\"" manifest "${manifest}")
string(REPLACE "\n" "\\n\"\n\"" manifest "${manifest}")
file(WRITE "${OUTPUT}" "
#ifdef __cplusplus
extern \"C\"
#endif
#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility(\"default\")))
#endif
const char peachpup_sources_v1[] =
\"${manifest}\";
")

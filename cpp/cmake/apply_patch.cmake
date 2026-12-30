# cmake -DSOURCE_DIR=<cppast checkout> -DPATCH=<file> -P apply_patch.cmake
# Applies PATCH once; a checkout that already has it is left alone.
find_package(Git REQUIRED)
function(git_apply result)
  execute_process(COMMAND "${GIT_EXECUTABLE}" apply --ignore-whitespace
                          --whitespace=nowarn ${ARGN} "${PATCH}"
                  WORKING_DIRECTORY "${SOURCE_DIR}"
                  RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
  set(${result} ${rc} PARENT_SCOPE)
endfunction()

git_apply(fits --check)
if(fits EQUAL 0)
  git_apply(applied)
endif()
if(fits EQUAL 0 AND applied EQUAL 0)
  message(STATUS "cppast: applied ${PATCH}")
else()
  git_apply(already --check --reverse)
  if(already EQUAL 0)
    message(STATUS "cppast: ${PATCH} is already applied")
  else()
    message(WARNING "cppast: ${PATCH} no longer applies to ${SOURCE_DIR}. "
                    "Unless upstream has fixed the same bugs, headers that "
                    "include others inside `extern \"C\" {` crash the tool.")
  endif()
endif()

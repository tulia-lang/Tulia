include_guard(GLOBAL)

# Embeds git commit hash, commit date, dirty status, and release-tag status.
# Falls back to a source-root VERSION_COMMIT file (for source tarballs without .git),
# then to "unknown". Explicit -DTULIA_GIT_* cache values win when provided.

if(NOT DEFINED TULIA_GIT_COMMIT)
    set(TULIA_GIT_COMMIT "unknown")
    set(TULIA_GIT_DATE "unknown")
    set(TULIA_GIT_DIRTY 0)
    set(TULIA_GIT_IS_TAGGED_RELEASE 0)

    if(EXISTS "${PROJECT_SOURCE_DIR}/.git")
        find_program(_tulia_git_exe git)
        if(_tulia_git_exe)
            execute_process(
                COMMAND "${_tulia_git_exe}" rev-parse HEAD
                WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
                OUTPUT_VARIABLE _tulia_sha
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET
                RESULT_VARIABLE _tulia_sha_rc
            )
            if(_tulia_sha_rc EQUAL 0 AND _tulia_sha)
                set(TULIA_GIT_COMMIT "${_tulia_sha}")

                execute_process(
                    COMMAND "${_tulia_git_exe}" show -s --format=%cs HEAD
                    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
                    OUTPUT_VARIABLE _tulia_date
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET
                    RESULT_VARIABLE _tulia_date_rc
                )
                if(_tulia_date_rc EQUAL 0 AND _tulia_date)
                    set(TULIA_GIT_DATE "${_tulia_date}")
                endif()

                execute_process(
                    COMMAND "${_tulia_git_exe}" status --porcelain --untracked-files=no
                    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
                    OUTPUT_VARIABLE _tulia_status
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET
                    RESULT_VARIABLE _tulia_status_rc
                )
                if(_tulia_status_rc EQUAL 0 AND NOT "${_tulia_status}" STREQUAL "")
                    set(TULIA_GIT_DIRTY 1)
                endif()

                if(TULIA_GIT_DIRTY EQUAL 0)
                    execute_process(
                        COMMAND "${_tulia_git_exe}" describe --tags --exact-match HEAD
                        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
                        OUTPUT_VARIABLE _tulia_tag
                        OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET
                        RESULT_VARIABLE _tulia_tag_rc
                    )
                    if(
                        _tulia_tag_rc EQUAL 0
                        AND (
                            "${_tulia_tag}" STREQUAL "v${PROJECT_VERSION}"
                            OR "${_tulia_tag}" STREQUAL "${PROJECT_VERSION}"
                        )
                    )
                        set(TULIA_GIT_IS_TAGGED_RELEASE 1)
                    endif()
                endif()
            endif()
        endif()
    elseif(EXISTS "${PROJECT_SOURCE_DIR}/VERSION_COMMIT")
        file(READ "${PROJECT_SOURCE_DIR}/VERSION_COMMIT" _tulia_vc)
        string(STRIP "${_tulia_vc}" _tulia_vc)
        separate_arguments(_tulia_vc_parts UNIX_COMMAND "${_tulia_vc}")
        list(LENGTH _tulia_vc_parts _tulia_vc_len)
        if(_tulia_vc_len GREATER_EQUAL 1)
            list(GET _tulia_vc_parts 0 TULIA_GIT_COMMIT)
        endif()
        if(_tulia_vc_len GREATER_EQUAL 2)
            list(GET _tulia_vc_parts 1 TULIA_GIT_DATE)
        endif()
    endif()
endif()

if(NOT DEFINED TULIA_GIT_DATE)
    set(TULIA_GIT_DATE "unknown")
endif()
if(NOT DEFINED TULIA_GIT_DIRTY)
    set(TULIA_GIT_DIRTY 0)
endif()
if(NOT DEFINED TULIA_GIT_IS_TAGGED_RELEASE)
    set(TULIA_GIT_IS_TAGGED_RELEASE 0)
endif()

# Strip characters that could break C string macro definitions.
string(REGEX REPLACE "[\"\\\r\n]" "" TULIA_GIT_COMMIT "${TULIA_GIT_COMMIT}")
string(REGEX REPLACE "[\"\\\r\n]" "" TULIA_GIT_DATE "${TULIA_GIT_DATE}")

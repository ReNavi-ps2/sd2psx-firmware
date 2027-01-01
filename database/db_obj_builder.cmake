string(TIMESTAMP date "%Y%m%d")

set(GAMEDB_${SYSTEM}_IN "gamedb${SYSTEM}_input")
set(GAMEDB_${SYSTEM}_BIN "gamedb${SYSTEM}.dat")
set(GAMEDB_${SYSTEM}_OBJ "${OUTPUT_DIR}/gamedb${SYSTEM}_${date}.o")

if(NOT EXISTS "${GAMEDB_${SYSTEM}_OBJ}")

find_package (Python3 COMPONENTS Interpreter Development)

file(GLOB files "${OUTPUT_DIR}/gamedb${SYSTEM}_*")
foreach(file ${files})
file(REMOVE "${file}")
endforeach()
file(MAKE_DIRECTORY ${GAMEDB_${SYSTEM}_IN})
# GitHub sometimes answers with an error or an empty file when many builds start
# at once, so a failed download or an unreadable file is fetched again.
foreach(pause 5 15 30 60 0)
    set(error "")
    foreach(url ${INPUT_URLS})
        get_filename_component(url_BASENAME ${url} NAME)
        file(DOWNLOAD "${url}" "${GAMEDB_${SYSTEM}_IN}/${url_BASENAME}" STATUS status TIMEOUT 120)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            string(APPEND error "${url}: ${status}\n")
        endif()
    endforeach()
    if(NOT error)
        execute_process(
            COMMAND ${CMAKE_COMMAND} -E env "PYTHONPATH=${REPO_ROOT}/ext/unidecode" ${Python3_EXECUTABLE} ${PYTHON_SCRIPT} ${SYSTEM} ${OUTPUT_DIR} "${GAMEDB_${SYSTEM}_IN}" "${GAMEDB_${SYSTEM}_BIN}"
            WORKING_DIRECTORY ${OUTPUT_DIR}
            OUTPUT_QUIET
            ERROR_VARIABLE error_text
            RESULT_VARIABLE result
        )
        if(result EQUAL 0)
            break()
        endif()
        set(error "${PYTHON_SCRIPT} failed (${result}):\n${error_text}")
    endif()
    if(pause EQUAL 0)
        message(FATAL_ERROR "Game database '${SYSTEM}' could not be built.\n${error}")
    endif()
    message(STATUS "Game database '${SYSTEM}': retry in ${pause} s\n${error}")
    execute_process(COMMAND ${CMAKE_COMMAND} -E sleep ${pause})
endforeach()
execute_process(
    COMMAND ${CMAKE_OBJCOPY} --input-target=binary --output-target=elf32-littlearm --binary-architecture arm --rename-section .data=.rodata "${GAMEDB_${SYSTEM}_BIN}" "${GAMEDB_${SYSTEM}_OBJ}"
    WORKING_DIRECTORY ${OUTPUT_DIR}
    OUTPUT_QUIET
    COMMAND_ERROR_IS_FATAL ANY
)

file(REMOVE_RECURSE "${OUTPUT_DIR}/${SYSTEM}")

endif()

file(CREATE_LINK ${GAMEDB_${SYSTEM}_OBJ} "${OUTPUT_DIR}/gamedb${SYSTEM}.o" SYMBOLIC)
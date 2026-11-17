set(contract_cases valid unpaired name_type unsupported_value missing_renderer runtime_level context_unpaired)
foreach(case IN LISTS contract_cases)
    try_compile(compiled
        PROJECT log-contract
        SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/project
        BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/${case}
        CMAKE_FLAGS
            -DCONTRACT_CASE=${case}
            -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DLOG_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        OUTPUT_VARIABLE diagnostic)
    if(case STREQUAL "valid")
        if(NOT compiled)
            message(FATAL_ERROR "valid logging contract did not compile:\n${diagnostic}")
        endif()
    else()
        if(compiled)
            message(FATAL_ERROR "invalid logging contract compiled: ${case}")
        endif()
        if(case STREQUAL "unpaired" OR case STREQUAL "context_unpaired")
            set(expected "logging arguments must alternate")
        elseif(case STREQUAL "name_type")
            set(expected "logging field names must be strings")
        elseif(case STREQUAL "unsupported_value")
            set(expected "logging value needs an owned")
        elseif(case STREQUAL "missing_renderer")
            set(expected "logging captured value needs")
        else()
            set(expected "constant|constexpr")
        endif()
        if(NOT diagnostic MATCHES "${expected}")
            message(FATAL_ERROR "${case} failed for an unexpected reason:\n${diagnostic}")
        endif()
    endif()
endforeach()
message(STATUS "Logging compile contracts: valid case accepted, six invalid cases rejected")

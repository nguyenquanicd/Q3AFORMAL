cmake_minimum_required(VERSION 3.20)
project(Q3AFORMAL LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    message(FATAL_ERROR "This build supports Linux and macOS. Use the PowerShell build on Windows.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(src "${CMAKE_CURRENT_SOURCE_DIR}/prototype/source")
set(checker "${CMAKE_CURRENT_SOURCE_DIR}/prototype/checker")
set(includes "${checker}" "${CMAKE_CURRENT_BINARY_DIR}")
foreach(component IN ITEMS source_manager frontend elaborator lowering sat replay bundle cache liveness four_state)
    list(APPEND includes "${src}/${component}")
endforeach()
file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${src}/*.cpp")
list(FILTER sources EXCLUDE REGEX "_win32[.]cpp$|/platform_support[.]cpp$")
file(GLOB_RECURSE identity_sources CONFIGURE_DEPENDS
    "${src}/*.cpp" "${src}/*.hpp" "${src}/*.inc" "${checker}/*.cpp" "${checker}/*.hpp")
option(Q3A_BUILD_DEVELOPMENT_PROFILES "Enable the development formal profiles" ON)
if(Q3A_BUILD_DEVELOPMENT_PROFILES)
    set(features Q3A_ENABLE_DEVELOPMENT_MEMORY Q3A_ENABLE_DEVELOPMENT_EVENT_MASK
        Q3A_ENABLE_DEVELOPMENT_SAMPLED_VALUES Q3A_ENABLE_DEVELOPMENT_LIVENESS Q3A_ENABLE_DEVELOPMENT_FOUR_STATE)
endif()
set(identity "${CMAKE_CURRENT_BINARY_DIR}/q3a_build_info.hpp")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/q3a-build-configuration-$<CONFIG>.txt"
    CONTENT "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR} ${CMAKE_OSX_ARCHITECTURES} ${CMAKE_OSX_DEPLOYMENT_TARGET} | $<CONFIG> | ${CMAKE_CXX_FLAGS} | ${CMAKE_CXX_FLAGS_RELEASE} | ${CMAKE_CXX_FLAGS_DEBUG} | ${features}")
add_custom_target(q3a-build-identity
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/linux_build_identity.py"
        "${identity}" "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
        "${CMAKE_CURRENT_BINARY_DIR}/q3a-build-configuration-$<CONFIG>.txt"
    DEPENDS ${identity_sources} CMakeLists.txt scripts/linux_build_identity.py
        "${CMAKE_CURRENT_BINARY_DIR}/q3a-build-configuration-$<CONFIG>.txt"
    BYPRODUCTS "${identity}"
    VERBATIM)

add_library(q3a-proof-core STATIC "${checker}/drat_checker.cpp" "${checker}/drat_prover.cpp"
    "${checker}/proof_artifact.cpp" "${src}/source_manager/platform_support.cpp")
target_include_directories(q3a-proof-core PUBLIC ${includes})
add_executable(q3aformal-sourcecheck ${sources} "${identity}")
add_dependencies(q3aformal-sourcecheck q3a-build-identity)
if(features)
    target_compile_definitions(q3aformal-sourcecheck PRIVATE ${features})
endif()
target_link_libraries(q3aformal-sourcecheck PRIVATE q3a-proof-core)
add_executable(q3aformal-proofcheck "${checker}/proof_cli.cpp")
target_link_libraries(q3aformal-proofcheck PRIVATE q3a-proof-core)

install(TARGETS q3aformal-sourcecheck q3aformal-proofcheck RUNTIME DESTINATION prototype/bin)
install(FILES prototype/pdr-pipeline.q3a prototype/pdr-cover.q3a
    prototype/four-state-cover.q3a prototype/batch-pipeline.q3b
    prototype/memory.q3a prototype/clocks.q3a prototype/sampled.q3a prototype/live.q3a DESTINATION prototype)
install(FILES prototype/corpus/source-model-vectors/pdr_pipeline.sv
    prototype/corpus/source-model-vectors/pdr_cover.sv prototype/corpus/source-model-vectors/four_state_cover.sv
    prototype/corpus/source-model-vectors/memory_example.sv prototype/corpus/source-model-vectors/clocks_example.sv
    prototype/corpus/source-model-vectors/sampled_example.sv prototype/corpus/source-model-vectors/live_example.sv
    DESTINATION prototype/corpus/source-model-vectors)
if(APPLE)
    set(macos_architecture "${CMAKE_SYSTEM_PROCESSOR}")
    if(CMAKE_OSX_ARCHITECTURES)
        set(macos_architecture "${CMAKE_OSX_ARCHITECTURES}")
    endif()
    if(macos_architecture MATCHES "^(arm64|aarch64)$")
        set(architecture arm64)
    elseif(macos_architecture MATCHES "^(x86_64|AMD64)$")
        set(architecture x64)
    else()
        message(FATAL_ERROR
            "Unsupported macOS package architecture '${macos_architecture}'. Build for one architecture: arm64 or x86_64.")
    endif()
    install(FILES docs/macos.md DESTINATION . RENAME README.md)
    set(CPACK_PACKAGE_FILE_NAME "q3aformal-macos-${architecture}")
else()
    install(FILES docs/linux.md DESTINATION . RENAME README.md)
    set(CPACK_PACKAGE_FILE_NAME q3aformal-linux-x64)
endif()
install(FILES ../LICENSE DESTINATION .)

enable_testing()
if(Q3A_BUILD_DEVELOPMENT_PROFILES)
    add_test(NAME unix-cli COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/prototype/tests/test_linux_cli.py"
        "$<TARGET_FILE:q3aformal-sourcecheck>" "$<TARGET_FILE:q3aformal-proofcheck>")
endif()

# These checks use local scripts excluded from repository checkouts.
set(local_tests "${CMAKE_CURRENT_SOURCE_DIR}/prototype/tests")
if(EXISTS "${local_tests}/test_manifest_filelists.py")
    add_test(NAME manifest-filelists COMMAND "${Python3_EXECUTABLE}"
        "${local_tests}/test_manifest_filelists.py" "$<TARGET_FILE:q3aformal-sourcecheck>")
else()
    message(STATUS "Local manifest-filelists test unavailable")
endif()

if(EXISTS "${local_tests}/test_linux_build_identity.py")
    add_test(NAME build-source-identity COMMAND "${Python3_EXECUTABLE}"
        "${local_tests}/test_linux_build_identity.py"
        --binary "$<TARGET_FILE:q3aformal-sourcecheck>"
        --build-directory "${CMAKE_CURRENT_BINARY_DIR}")
else()
    message(STATUS "Local build-source-identity test unavailable")
endif()

set(CPACK_GENERATOR TGZ)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)

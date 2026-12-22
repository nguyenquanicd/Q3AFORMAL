cmake_minimum_required(VERSION 3.20)
project(Q3AFORMAL LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    message(FATAL_ERROR "This build supports Linux and macOS. Use the PowerShell build on Windows.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Python3 COMPONENTS Interpreter QUIET)
find_program(CARGO_EXECUTABLE cargo REQUIRED)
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
set(identity_rust_manifest "${CMAKE_CURRENT_SOURCE_DIR}/../rust/build-identity/Cargo.toml")
set(identity_rust_source "${CMAKE_CURRENT_SOURCE_DIR}/../rust/build-identity/src/main.rs")
set(rust_app_root "${CMAKE_CURRENT_SOURCE_DIR}/../rust/app")
set(rust_app_manifest "${rust_app_root}/Cargo.toml")
set(target_processor "${CMAKE_SYSTEM_PROCESSOR}")
set(rust_target_env)
if(APPLE)
    if(CMAKE_OSX_ARCHITECTURES)
        list(LENGTH CMAKE_OSX_ARCHITECTURES architecture_count)
        if(NOT architecture_count EQUAL 1)
            message(FATAL_ERROR "Select one macOS architecture per build. Build and package arm64 and x86_64 separately.")
        endif()
        set(target_processor "${CMAKE_OSX_ARCHITECTURES}")
    endif()
    if(target_processor MATCHES "^(arm64|aarch64)$")
        set(rust_target aarch64-apple-darwin)
        set(package_platform macos-arm64)
    elseif(target_processor MATCHES "^(x86_64|AMD64|amd64)$")
        set(rust_target x86_64-apple-darwin)
        set(package_platform macos-x64)
    else()
        message(FATAL_ERROR "Unsupported macOS target architecture ${target_processor}")
    endif()
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND rust_target_env "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
    endif()
    if(IS_ABSOLUTE "${CMAKE_OSX_SYSROOT}")
        list(APPEND rust_target_env "SDKROOT=${CMAKE_OSX_SYSROOT}")
    endif()
elseif(target_processor MATCHES "^(x86_64|AMD64|amd64)$")
    set(rust_target x86_64-unknown-linux-gnu)
    set(package_platform linux-x64)
else()
    message(FATAL_ERROR "Unsupported Linux target architecture ${target_processor}")
endif()
set(rust_target_dir "${CMAKE_CURRENT_BINARY_DIR}/rust-target")
set(rust_release_dir "${rust_target_dir}/${rust_target}/release")
set(rust_sourcecheck_binary "${rust_release_dir}/${CMAKE_EXECUTABLE_PREFIX}q3aformal-sourcecheck${CMAKE_EXECUTABLE_SUFFIX}")
set(rust_reference_binary "${rust_release_dir}/${CMAKE_EXECUTABLE_PREFIX}q3aformal-sourcecheck-reference${CMAKE_EXECUTABLE_SUFFIX}")
set(rust_proofcheck_binary "${rust_release_dir}/${CMAKE_EXECUTABLE_PREFIX}q3aformal-proofcheck${CMAKE_EXECUTABLE_SUFFIX}")
set(rust_install_binary "${rust_release_dir}/${CMAKE_EXECUTABLE_PREFIX}q3aformal-install${CMAKE_EXECUTABLE_SUFFIX}")
file(GLOB_RECURSE rust_app_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/app/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/app/src/*.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/bundle/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/frontend/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/four-state/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/json/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/model/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/native-debug/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/sat/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/source-manager/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/transition/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/waveform/src/*.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/waveform/src/viewer.html")
set(rust_manifests
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/app/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/app/Cargo.lock"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/app/build.rs"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/bundle/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/frontend/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/four-state/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/json/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/model/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/native-debug/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/sat/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/source-manager/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/transition/Cargo.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/../rust/waveform/Cargo.toml")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/q3a-build-configuration-$<CONFIG>.txt"
    CONTENT "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR} ${CMAKE_OSX_ARCHITECTURES} ${CMAKE_OSX_DEPLOYMENT_TARGET} | $<CONFIG> | ${CMAKE_CXX_FLAGS} | ${CMAKE_CXX_FLAGS_RELEASE} | ${CMAKE_CXX_FLAGS_DEBUG} | ${features}")
add_custom_target(q3a-build-identity
    COMMAND "${CMAKE_COMMAND}" -E env "CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR}/cargo-target"
        "${CARGO_EXECUTABLE}" run --quiet --offline --target host-tuple
        --manifest-path "${identity_rust_manifest}" --
        "${identity}" "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
        "${CMAKE_CURRENT_BINARY_DIR}/q3a-build-configuration-$<CONFIG>.txt" "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS ${identity_sources} CMakeLists.txt
        "${identity_rust_manifest}" "${identity_rust_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/q3a-build-configuration-$<CONFIG>.txt"
    BYPRODUCTS "${identity}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    VERBATIM)

add_library(q3a-proof-core STATIC "${checker}/drat_checker.cpp" "${checker}/drat_prover.cpp"
    "${checker}/proof_artifact.cpp" "${src}/source_manager/platform_support.cpp")
target_include_directories(q3a-proof-core PUBLIC ${includes})
add_executable(q3aformal-sourcecheck-reference ${sources} "${identity}")
add_dependencies(q3aformal-sourcecheck-reference q3a-build-identity)
if(features)
    target_compile_definitions(q3aformal-sourcecheck-reference PRIVATE ${features})
endif()
target_link_libraries(q3aformal-sourcecheck-reference PRIVATE q3a-proof-core)
# Cross builds cannot execute the target during compilation. The shipped
# reference executable still serves the version route for those builds.
set(rust_sourcecheck_version_env)
if(NOT CMAKE_CROSSCOMPILING AND
   (NOT APPLE OR NOT CMAKE_OSX_ARCHITECTURES OR CMAKE_HOST_SYSTEM_PROCESSOR IN_LIST CMAKE_OSX_ARCHITECTURES))
    set(rust_sourcecheck_version_env
        "Q3AFORMAL_BUILD_REFERENCE_BINARY=$<TARGET_FILE:q3aformal-sourcecheck-reference>")
endif()
add_custom_command(
    OUTPUT "${rust_sourcecheck_binary}"
    COMMAND "${CMAKE_COMMAND}" -E env --unset=Q3AFORMAL_BUILD_REFERENCE_BINARY
        "CARGO_TARGET_DIR=${rust_target_dir}" ${rust_sourcecheck_version_env} ${rust_target_env}
        "${CARGO_EXECUTABLE}" build --locked --offline --release --target "${rust_target}"
        --manifest-path "${rust_app_manifest}" --bin q3aformal-sourcecheck
    DEPENDS ${rust_app_sources} ${rust_manifests} q3aformal-sourcecheck-reference
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
    COMMENT "Building the Rust sourcecheck front door"
    VERBATIM)
add_custom_command(
    OUTPUT "${rust_reference_binary}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${rust_release_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:q3aformal-sourcecheck-reference>" "${rust_reference_binary}"
    DEPENDS q3aformal-sourcecheck-reference
    COMMENT "Staging the frozen C++ fallback beside the Rust front door"
    VERBATIM)
add_custom_target(q3aformal-sourcecheck ALL DEPENDS "${rust_sourcecheck_binary}" "${rust_reference_binary}")
add_custom_command(
    OUTPUT "${rust_proofcheck_binary}" "${rust_install_binary}"
    COMMAND "${CMAKE_COMMAND}" -E env --unset=Q3AFORMAL_BUILD_REFERENCE_BINARY
        "CARGO_TARGET_DIR=${rust_target_dir}" ${rust_target_env}
        "${CARGO_EXECUTABLE}" build --locked --offline --release --target "${rust_target}"
        --manifest-path "${rust_app_manifest}" --bin q3aformal-proofcheck --bin q3aformal-install
    DEPENDS ${rust_app_sources} ${rust_manifests}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
    COMMENT "Building the Rust proof checker and archive verifier"
    VERBATIM)
add_custom_target(q3aformal-proofcheck ALL DEPENDS "${rust_proofcheck_binary}" "${rust_install_binary}")

install(PROGRAMS "${rust_sourcecheck_binary}" "${rust_reference_binary}" DESTINATION prototype/bin)
install(PROGRAMS "${rust_proofcheck_binary}" "${rust_install_binary}" DESTINATION prototype/bin)
install(FILES prototype/pdr-pipeline.q3a prototype/pdr-cover.q3a
    prototype/four-state-cover.q3a prototype/batch-pipeline.q3b DESTINATION prototype)
install(FILES prototype/corpus/source-model-vectors/pdr_pipeline.sv
    prototype/corpus/source-model-vectors/pdr_cover.sv prototype/corpus/source-model-vectors/four_state_cover.sv
    DESTINATION prototype/corpus/source-model-vectors)
if(APPLE)
    install(FILES docs/macos.md DESTINATION . RENAME README.md)
else()
    install(FILES docs/linux.md DESTINATION . RENAME README.md)
endif()
set(CPACK_PACKAGE_FILE_NAME "q3aformal-${package_platform}")
install(FILES ../LICENSE DESTINATION .)

enable_testing()
if(Python3_Interpreter_FOUND)
    if(Q3A_BUILD_DEVELOPMENT_PROFILES)
        add_test(NAME unix-cli COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/prototype/tests/test_linux_cli.py"
            "${rust_sourcecheck_binary}" "${rust_proofcheck_binary}")
    endif()

    add_test(NAME manifest-filelists COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/prototype/tests/test_manifest_filelists.py"
        "${rust_sourcecheck_binary}")

    add_test(NAME build-source-identity COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/prototype/tests/test_linux_build_identity.py"
        --binary "${rust_sourcecheck_binary}"
        --build-directory "${CMAKE_CURRENT_BINARY_DIR}")
else()
    message(STATUS "Python 3 not found; Python-authored CTest checks will not be registered")
endif()

set(CPACK_GENERATOR TGZ)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)

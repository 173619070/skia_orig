function(configure_compare_gpu_target target)
    target_include_directories(${target} BEFORE PRIVATE
        "${EXAMPLE_ROOT}/ported_skia"
        "${EXAMPLE_ROOT}"
        "${COMPARE_ROOT}"
        "${SKIA_ROOT}"
        "${EXPAT_INCLUDE_DIR}"
        "${VULKAN_SDK}/Include"
    )
    target_compile_definitions(${target} PRIVATE
        SK_RELEASE
        NDEBUG
        SK_SUPPORT_GPU=1
        SK_GANESH
        SKIA_EXAMPLE_ROOT="${EXAMPLE_ROOT}"
        SKIA_COMPARE_ROOT="${COMPARE_ROOT}"
    )
    target_link_libraries(${target} PRIVATE
        "${EXPAT_LIB}"
        ${VULKAN_LIB}
    )
endfunction()

function(configure_compare_basic_target target)
    target_include_directories(${target} BEFORE PRIVATE
        "${EXAMPLE_ROOT}/ported_skia"
        "${EXAMPLE_ROOT}"
        "${COMPARE_ROOT}"
        "${SKIA_ROOT}"
    )
    target_compile_definitions(${target} PRIVATE
        SK_RELEASE
        NDEBUG
        SKIA_EXAMPLE_ROOT="${EXAMPLE_ROOT}"
        SKIA_COMPARE_ROOT="${COMPARE_ROOT}"
    )
endfunction()

add_executable(SkiaPortedPlanDump
    ${PLAN_DUMP_COMMON_SRCS}
    ${PORTED_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaPortedPlanDump.cpp"
)
configure_compare_gpu_target(SkiaPortedPlanDump)

add_executable(SkiaOfficialPlanDump
    ${PLAN_DUMP_COMMON_SRCS}
    ${OFFICIAL_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaOfficialPlanDump.cpp"
)
target_include_directories(SkiaOfficialPlanDump BEFORE PRIVATE "${SKIA_ROOT}")
configure_compare_gpu_target(SkiaOfficialPlanDump)

add_executable(SkiaDumpCompare
    "${COMPARE_ROOT}/SkiaPlanDumpIO.cpp"
    "${COMPARE_ROOT}/SkiaDumpCompare.cpp"
)
configure_compare_basic_target(SkiaDumpCompare)

add_executable(SkiaPathSignatureDump
    ${PATH_SIGNATURE_DUMP_SRCS}
    "${COMPARE_ROOT}/SkiaPathSignatureDump.cpp"
)
target_include_directories(SkiaPathSignatureDump BEFORE PRIVATE
    "${EXAMPLE_ROOT}/ported_skia"
    "${EXAMPLE_ROOT}"
    "${COMPARE_ROOT}"
    "${SKIA_ROOT}"
    "${EXPAT_INCLUDE_DIR}"
)
target_compile_definitions(SkiaPathSignatureDump PRIVATE
    SK_RELEASE
    NDEBUG
    SKIA_EXAMPLE_ROOT="${EXAMPLE_ROOT}"
    SKIA_COMPARE_ROOT="${COMPARE_ROOT}"
)
target_link_libraries(SkiaPathSignatureDump PRIVATE
    "${EXPAT_LIB}"
)

add_custom_target(Phase0Regression
    COMMAND "${POWERSHELL_EXE}"
            -ExecutionPolicy Bypass
            -File "${COMPARE_ROOT}/RunPhase0Regression.ps1"
            -BuildDir "${CMAKE_BINARY_DIR}"
            -Config "$<CONFIG>"
            -ManifestPath "${COMPARE_ROOT}/phase0_cases/manifest.json"
    DEPENDS
        SkiaPortedPlanDump
        SkiaOfficialPlanDump
        SkiaDumpCompare
    USES_TERMINAL
)

add_custom_target(Phase1Regression
    COMMAND "${POWERSHELL_EXE}"
            -ExecutionPolicy Bypass
            -File "${COMPARE_ROOT}/RunPhase1Regression.ps1"
            -BuildDir "${CMAKE_BINARY_DIR}"
            -Config "$<CONFIG>"
            -ManifestPath "${COMPARE_ROOT}/phase1_cases/manifest.json"
    DEPENDS
        SkiaPathSignatureDump
        SkiaPortedPlanDump
        SkiaOfficialPlanDump
        SkiaDumpCompare
    USES_TERMINAL
)

add_executable(SkiaPhase3Regression
    ${PLAN_DUMP_COMMON_SRCS}
    ${PORTED_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaPhase3Regression.cpp"
)
configure_compare_gpu_target(SkiaPhase3Regression)

add_custom_target(Phase3Regression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase3_regression/$<CONFIG>"
    COMMAND "$<TARGET_FILE:SkiaPhase3Regression>"
            "${CMAKE_BINARY_DIR}/phase3_regression/$<CONFIG>/phase3_regression_summary.md"
    DEPENDS
        SkiaPhase3Regression
    USES_TERMINAL
)

add_executable(SkiaPhase4Regression
    ${PORTED_SKIA_BASE_SRCS}
    ${PORTED_SKIA_CORE_SRCS}
    "${EXAMPLE_ROOT}/ported_skia/src/ports/SkLog_win.cpp"
    "${EXAMPLE_ROOT}/ported_skia/src/ports/SkMemory_malloc.cpp"
    "${COMPARE_ROOT}/SkiaPhase4Regression.cpp"
)
configure_compare_basic_target(SkiaPhase4Regression)

add_custom_target(Phase4Regression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase4_regression/$<CONFIG>"
    COMMAND "$<TARGET_FILE:SkiaPhase4Regression>"
            "${CMAKE_BINARY_DIR}/phase4_regression/$<CONFIG>/phase4_regression_summary.md"
    DEPENDS
        SkiaPhase4Regression
    USES_TERMINAL
)

add_executable(SkiaPhase5Regression
    ${PLAN_DUMP_COMMON_SRCS}
    ${PORTED_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaPhase5Regression.cpp"
)
configure_compare_gpu_target(SkiaPhase5Regression)

add_custom_target(Phase5Regression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase5_regression/$<CONFIG>"
    COMMAND "$<TARGET_FILE:SkiaPhase5Regression>"
            "${CMAKE_BINARY_DIR}/phase5_regression/$<CONFIG>/phase5_regression_summary.md"
    DEPENDS
        SkiaPhase5Regression
    USES_TERMINAL
)

add_executable(SkiaPhase6Regression
    ${PLAN_DUMP_COMMON_SRCS}
    ${PORTED_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaPhase6Regression.cpp"
)
configure_compare_gpu_target(SkiaPhase6Regression)

add_custom_target(Phase6Regression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase6_regression/$<CONFIG>"
    COMMAND "$<TARGET_FILE:SkiaPhase6Regression>"
            "${CMAKE_BINARY_DIR}/phase6_regression/$<CONFIG>/phase6_regression_summary.md"
    DEPENDS
        SkiaPhase6Regression
    USES_TERMINAL
)

add_executable(SkiaPhase7Regression
    ${PLAN_DUMP_COMMON_SRCS}
    ${PORTED_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaPhase7Regression.cpp"
)
configure_compare_gpu_target(SkiaPhase7Regression)

add_custom_target(Phase7Regression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase7_regression/$<CONFIG>"
    COMMAND "$<TARGET_FILE:SkiaPhase7Regression>"
            "${CMAKE_BINARY_DIR}/phase7_regression/$<CONFIG>/phase7_regression_summary.md"
    DEPENDS
        SkiaPhase7Regression
    USES_TERMINAL
)

add_executable(SkiaPhase8Regression
    ${PLAN_DUMP_COMMON_SRCS}
    ${PORTED_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaPhase8Regression.cpp"
)
configure_compare_gpu_target(SkiaPhase8Regression)

add_custom_target(Phase8Regression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase8_regression/$<CONFIG>"
    COMMAND "$<TARGET_FILE:SkiaPhase8Regression>"
            "${CMAKE_BINARY_DIR}/phase8_regression/$<CONFIG>/phase8_regression_summary.md"
    DEPENDS
        SkiaPhase8Regression
    USES_TERMINAL
)

add_executable(SkiaPhase10Regression
    ${PLAN_DUMP_COMMON_SRCS}
    ${PORTED_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaPhase10Regression.cpp"
)
configure_compare_gpu_target(SkiaPhase10Regression)

add_custom_target(Phase10Regression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase10_regression/$<CONFIG>"
    COMMAND "$<TARGET_FILE:SkiaPhase10Regression>"
            "${CMAKE_BINARY_DIR}/phase10_regression/$<CONFIG>/phase10_regression_summary.md"
    DEPENDS
        SkiaPhase10Regression
    USES_TERMINAL
)

add_executable(SkiaPhase10ARegression
    ${PLAN_DUMP_COMMON_SRCS}
    ${PORTED_PLAN_DUMP_ALGO_SRCS}
    "${COMPARE_ROOT}/SkiaPhase10ARegression.cpp"
)
configure_compare_gpu_target(SkiaPhase10ARegression)

add_custom_target(Phase10ARegression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase10a_regression/$<CONFIG>"
    COMMAND "$<TARGET_FILE:SkiaPhase10ARegression>"
            "${CMAKE_BINARY_DIR}/phase10a_regression/$<CONFIG>/phase10a_regression_summary.md"
    DEPENDS
        SkiaPhase10ARegression
    USES_TERMINAL
)

add_custom_target(PortedSkiaCompareSummary
    COMMAND "${POWERSHELL_EXE}"
            -ExecutionPolicy Bypass
            -File "${COMPARE_ROOT}/RunPortedSkiaCompare.ps1"
            -RepoRoot "${SKIA_ROOT}"
            -PortedRoot "${EXAMPLE_ROOT}/ported_skia"
            -OutputJson "${CMAKE_BINARY_DIR}/ported_skia_compare_summary/$<CONFIG>/ported_skia_compare_summary.json"
    USES_TERMINAL
)

add_custom_target(Phase11Regression
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/phase11_regression/$<CONFIG>"
    COMMAND "${POWERSHELL_EXE}"
            -ExecutionPolicy Bypass
            -File "${COMPARE_ROOT}/RunPhase11Regression.ps1"
            -RepoRoot "${SKIA_ROOT}"
            -PortedRoot "${EXAMPLE_ROOT}/ported_skia"
            -OutputJson "${CMAKE_BINARY_DIR}/phase11_regression/$<CONFIG>/phase11_regression.json"
            -SummaryPath "${CMAKE_BINARY_DIR}/phase11_regression/$<CONFIG>/phase11_regression_summary.md"
    DEPENDS
        Phase10ARegression
    USES_TERMINAL
)

add_executable(SkiaPortedPatchDump
    "${COMPARE_ROOT}/SkiaPortedPatchDump.cpp"
    "${EXAMPLE_ROOT}/SkiaPathMeshPort.cpp"
    "${EXAMPLE_ROOT}/SkiaPathMeshCopied.cpp"
    "${EXAMPLE_ROOT}/SkiaSvgPathLoader.cpp"
    "${COMPARE_ROOT}/SkiaPatchDumpIO.cpp"
    ${PORTED_SKIA_BASE_SRCS}
    ${PORTED_SKIA_CORE_SRCS}
    ${PORTED_SKIA_SVG_PARSER_SRCS}
    "${EXAMPLE_ROOT}/ported_skia/src/ports/SkLog_win.cpp"
    "${EXAMPLE_ROOT}/ported_skia/src/ports/SkMemory_malloc.cpp"
    "${EXAMPLE_ROOT}/ported_skia/src/gpu/ganesh/geometry/GrPathUtils.cpp"
    "${EXAMPLE_ROOT}/ported_skia/src/gpu/ganesh/geometry/GrTriangulator.cpp"
    "${EXAMPLE_ROOT}/ported_skia/src/gpu/tessellate/Tessellation.cpp"
    "${EXAMPLE_ROOT}/ported_skia/src/gpu/tessellate/FixedCountBufferUtils.cpp"
)
target_include_directories(SkiaPortedPatchDump BEFORE PRIVATE
    "${EXAMPLE_ROOT}/ported_skia"
    "${EXAMPLE_ROOT}"
    "${COMPARE_ROOT}"
    "${SKIA_ROOT}"
    "${EXPAT_INCLUDE_DIR}"
)
target_compile_definitions(SkiaPortedPatchDump PRIVATE
    SK_RELEASE
    NDEBUG
    SKIA_EXAMPLE_ROOT="${EXAMPLE_ROOT}"
    SKIA_COMPARE_ROOT="${COMPARE_ROOT}"
)
target_link_libraries(SkiaPortedPatchDump PRIVATE
    "${EXPAT_LIB}"
)

if(SKIA_LIB)
    add_executable(SkiaOfficialPatchDump
        "${COMPARE_ROOT}/SkiaOfficialPatchDump.cpp"
        "${EXAMPLE_ROOT}/SkiaSvgPathLoader.cpp"
        "${EXAMPLE_ROOT}/SkiaPathMeshPort.cpp"
        "${COMPARE_ROOT}/SkiaPatchDumpIO.cpp"
        ${PORTED_SKIA_SVG_PARSER_SRCS}
    )

    target_include_directories(SkiaOfficialPatchDump BEFORE PRIVATE
        "${EXAMPLE_ROOT}/ported_skia"
        "${EXAMPLE_ROOT}"
        "${COMPARE_ROOT}"
        "${EXPAT_INCLUDE_DIR}"
        "${SKIA_ROOT}"
    )

    target_compile_definitions(SkiaOfficialPatchDump PRIVATE
        SK_RELEASE
        NDEBUG
        SK_SUPPORT_GPU=1
        SK_GANESH
        SKIA_EXAMPLE_ROOT="${EXAMPLE_ROOT}"
        SKIA_COMPARE_ROOT="${COMPARE_ROOT}"
    )

    target_link_libraries(SkiaOfficialPatchDump PRIVATE
        "${EXPAT_LIB}"
        ${SKIA_LIB}
        ${SKIA_DEPS}
        Opengl32.lib
        Gdi32.lib
        User32.lib
        Advapi32.lib
        Ole32.lib
        OleAut32.lib
        windowscodecs.lib
        Bcrypt.lib
        Dwrite.lib
        Usp10.lib
    )

    add_custom_target(PatchDumpRegression
        COMMAND "${POWERSHELL_EXE}"
                -ExecutionPolicy Bypass
                -File "${COMPARE_ROOT}/RunPatchDumpRegression.ps1"
                -BuildDir "${CMAKE_BINARY_DIR}"
                -Config "$<CONFIG>"
                -ManifestPath "${COMPARE_ROOT}/patch_cases/manifest.json"
        DEPENDS
            SkiaPortedPatchDump
            SkiaOfficialPatchDump
            SkiaDumpCompare
        USES_TERMINAL
    )
else()
    message(STATUS "skia.lib not found. Skipping SkiaOfficialPatchDump.")
endif()

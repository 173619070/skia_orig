if(wxWidgets_FOUND)
    function(remap_ported_demo_paths out_var in_var)
        set(remapped_files)
        foreach(file IN LISTS ${in_var})
            string(REPLACE "${EXAMPLE_ROOT}/ported_skia/" "${EXAMPLE_ROOT}/ported_skia_demo/ported_skia/" remapped_file "${file}")
            list(APPEND remapped_files "${remapped_file}")
        endforeach()
        set(${out_var} "${remapped_files}" PARENT_SCOPE)
    endfunction()

    remap_ported_demo_paths(DEMO_PATH_MESH_COPIED_SKIA_RUNTIME_SRCS PATH_MESH_COPIED_SKIA_RUNTIME_SRCS)
    remap_ported_demo_paths(DEMO_PATH_MESH_COPIED_SKIA_PORTED_OP_FILES PATH_MESH_COPIED_SKIA_PORTED_OP_FILES)

    set(PATH_MESH_COPIED_SKIA_RUNTIME_HDRS
        "${EXAMPLE_ROOT}/SkiaCpuGpuBuffers.h"
        "${EXAMPLE_ROOT}/SkiaCpuMeshDrawTarget.h"
        "${EXAMPLE_ROOT}/SkiaCpuOpFlushState.h"
        "${EXAMPLE_ROOT}/SkiaCpuPrePrepare.h"
        "${EXAMPLE_ROOT}/SkiaPatchVkUpload.h"
        "${EXAMPLE_ROOT}/SkiaPathMeshPort.h"
        "${EXAMPLE_ROOT}/SkiaProbeTypes.h"
        "${EXAMPLE_ROOT}/SkiaShaderCompat.h"
        "${EXAMPLE_ROOT}/SkiaSimpleHardClip.h"
        "${EXAMPLE_ROOT}/SkiaSvgPathLoader.h"
        "${EXAMPLE_ROOT}/SkiaTessellatorAccess.h"
        "${EXAMPLE_ROOT}/SkiaTessPlanVk.h"
        "${EXAMPLE_ROOT}/SkiaVkBufferUtils.h"
        "${EXAMPLE_ROOT}/SkiaVkTessPlanExecutor.h"
    )
    set_source_files_properties(${PATH_MESH_COPIED_SKIA_RUNTIME_HDRS} PROPERTIES HEADER_FILE_ONLY TRUE)

    add_executable(wxSkiaDemo WIN32
        "${EXAMPLE_ROOT}/wxSkiaVulkanDemo.cpp"
        "${SKIA_ROOT}/tools/gpu/vk/VkTestUtils.cpp"
        "${SKIA_ROOT}/tools/gpu/vk/VkTestHelper.cpp"
        "${SKIA_ROOT}/tools/gpu/vk/VkTestMemoryAllocator.cpp"
        "${SKIA_ROOT}/src/gpu/vk/VulkanExtensions.cpp"
        "${SKIA_ROOT}/src/gpu/vk/VulkanPreferredFeatures.cpp"
        "${SKIA_ROOT}/src/gpu/vk/VulkanInterface.cpp"
        "${SKIA_ROOT}/src/gpu/vk/vulkanmemoryallocator/VulkanAMDMemoryAllocator.cpp"
        "${SKIA_ROOT}/third_party/externals/vulkanmemoryallocator/src/VmaUsage.cpp"
    )

    set_property(TARGET wxSkiaDemo PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    target_compile_options(wxSkiaDemo PRIVATE "/MD")
    target_compile_definitions(wxSkiaDemo PRIVATE
        ${wxWidgets_DEFINITIONS}
        wxDEBUG_LEVEL=0
        __WXMSW__
    )
    if(wxWidgets_CXX_FLAGS_LIST)
        target_compile_options(wxSkiaDemo PRIVATE ${wxWidgets_CXX_FLAGS_LIST})
    endif()

    target_include_directories(wxSkiaDemo PRIVATE
        ${wxWidgets_INCLUDE_DIRS}
        ${SKIA_ROOT}
        "${SKIA_ROOT}/third_party/externals/vulkanmemoryallocator/include"
        "${VULKAN_SDK}/Include"
    )

    set_target_properties(wxSkiaDemo PROPERTIES
        LINK_FLAGS "/NODEFAULTLIB:LIBCMT /NODEFAULTLIB:LIBCMTD"
        WIN32_EXECUTABLE TRUE
    )

    target_link_libraries(wxSkiaDemo PRIVATE
        ${wxWidgets_LIBRARIES}
        ${SKIA_LIB}
        ${SKIA_DEPS}
        ${VULKAN_LIB}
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

    add_executable(PathMeshCopiedSkiaDemo WIN32
        "${EXAMPLE_ROOT}/SkiaPathMeshCopiedDemo.cpp"
    )
    add_library(PathMeshCopiedRuntime STATIC
        ${DEMO_PATH_MESH_COPIED_SKIA_RUNTIME_SRCS}
        ${DEMO_PATH_MESH_COPIED_SKIA_PORTED_OP_FILES}
    )
    source_group(
        TREE "${EXAMPLE_ROOT}"
        PREFIX "Source Files"
        FILES
            ${DEMO_PATH_MESH_COPIED_SKIA_RUNTIME_SRCS}
            ${DEMO_PATH_MESH_COPIED_SKIA_PORTED_OP_FILES}
    )
    target_include_directories(PathMeshCopiedRuntime BEFORE PUBLIC
        "${EXAMPLE_ROOT}/ported_skia_demo"
        "${EXAMPLE_ROOT}/ported_skia_demo/ported_skia"
        "${EXPAT_INCLUDE_DIR}"
        "${VULKAN_SDK}/Include"
    )
    target_compile_definitions(PathMeshCopiedRuntime PRIVATE
        SK_RELEASE
        NDEBUG
    )
    set_property(TARGET PathMeshCopiedRuntime PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    target_compile_options(PathMeshCopiedRuntime PRIVATE "/MD")

    target_sources(PathMeshCopiedSkiaDemo PRIVATE ${PATH_MESH_COPIED_SKIA_RUNTIME_HDRS})
    source_group(
        TREE "${EXAMPLE_ROOT}"
        PREFIX "Source Files"
        FILES
            "${EXAMPLE_ROOT}/SkiaPathMeshCopiedDemo.cpp"
            ${PATH_MESH_COPIED_SKIA_RUNTIME_HDRS}
    )

    target_include_directories(PathMeshCopiedSkiaDemo BEFORE PRIVATE
        "${EXAMPLE_ROOT}"
        "${EXAMPLE_ROOT}/ported_skia_demo"
        "${EXAMPLE_ROOT}/ported_skia_demo/ported_skia"
        ${wxWidgets_INCLUDE_DIRS}
        "${VULKAN_SDK}/Include"
    )

    target_compile_definitions(PathMeshCopiedSkiaDemo PRIVATE
        SK_RELEASE
        NDEBUG
        ${wxWidgets_DEFINITIONS}
        wxDEBUG_LEVEL=0
        __WXMSW__
    )
    if(wxWidgets_CXX_FLAGS_LIST)
        target_compile_options(PathMeshCopiedSkiaDemo PRIVATE ${wxWidgets_CXX_FLAGS_LIST})
    endif()

    set_property(TARGET PathMeshCopiedSkiaDemo PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    target_compile_options(PathMeshCopiedSkiaDemo PRIVATE "/MD")
    set_target_properties(PathMeshCopiedSkiaDemo PROPERTIES WIN32_EXECUTABLE TRUE)

    target_link_libraries(PathMeshCopiedSkiaDemo PRIVATE
        PathMeshCopiedRuntime
        ${wxWidgets_LIBRARIES}
        ${VULKAN_LIB}
        "${EXPAT_LIB}"
        "E:/OrcaSlicer/deps/build/OrcaSlicer_dep/usr/local/lib/libpng16_static.lib"
        "E:/OrcaSlicer/deps/build/OrcaSlicer_dep/usr/local/lib/zlib.lib"
        User32.lib
        Gdi32.lib
        Kernel32.lib
        Winmm.lib
        Comctl32.lib
        Uuid.lib
        Oleacc.lib
        Uxtheme.lib
        Rpcrt4.lib
        Shlwapi.lib
        Version.lib
        Wsock32.lib
        Winspool.lib
        Shell32.lib
        Ole32.lib
        OleAut32.lib
        Comdlg32.lib
        Advapi32.lib
    )

    set_target_properties(PathMeshCopiedSkiaDemo PROPERTIES FOLDER "demo")
    set_target_properties(PathMeshCopiedRuntime PROPERTIES FOLDER "demo/runtime")
    set_target_properties(wxSkiaDemo PROPERTIES FOLDER "demo/legacy")
else()
    message(STATUS "wxWidgets not found. Skipping PathMeshCopiedSkiaDemo and wxSkiaDemo.")
endif()

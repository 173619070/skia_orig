cmake_minimum_required(VERSION 3.10)

cmake_policy(SET CMP0091 NEW)

project(SkiaVulkanExample)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

string(REPLACE "/MDd" "/MD" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
string(REPLACE "/MTd" "/MD" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
string(REPLACE "/MT" "/MD" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")

add_compile_definitions(_ITERATOR_DEBUG_LEVEL=0)

set(SKIA_ROOT "E:/skia")
set(EXAMPLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(DEMO_ROOT "${EXAMPLE_ROOT}/demo")
set(COMPARE_ROOT "${EXAMPLE_ROOT}/ported_skia_compare")
set(SKIA_OUT_DIR "${SKIA_ROOT}/out/Static")
set(EXPAT_INCLUDE_DIR "E:/OrcaSlicer/deps/build/OrcaSlicer_dep/usr/local/include")
set(EXPAT_LIB "E:/OrcaSlicer/deps/build/OrcaSlicer_dep/usr/local/lib/expat.lib")

set(VULKAN_SDK "C:/VulkanSDK/1.4.304.1")
find_program(POWERSHELL_EXE NAMES powershell pwsh REQUIRED)

add_definitions(-DSK_VULKAN -DSK_SUPPORT_GPU=1 -DSK_GL=1 -DSK_GANESH -DVK_USE_PLATFORM_WIN32_KHR -DNOMINMAX -DWIN32_LEAN_AND_MEAN)

find_library(SKIA_LIB NAMES skia PATHS ${SKIA_OUT_DIR} NO_DEFAULT_PATH)
find_library(VULKAN_LIB NAMES vulkan-1 PATHS "${VULKAN_SDK}/Lib" NO_DEFAULT_PATH)

find_library(SKIA_GANESH_GL_LIB NAMES skia_gl PATHS ${SKIA_OUT_DIR} NO_DEFAULT_PATH)
find_library(SKIA_GANESH_VK_LIB NAMES skia_vulkan PATHS ${SKIA_OUT_DIR} NO_DEFAULT_PATH)
file(GLOB SKIA_DEPS "${SKIA_OUT_DIR}/*.lib")
set(SKIA_NON_CORE_DEPS ${SKIA_DEPS})
list(FILTER SKIA_NON_CORE_DEPS EXCLUDE REGEX "([/\\\\]|^)skia(_.*)?\\.lib$")

set(wxWidgets_USE_DEBUG ON)
set(wxWidgets_USE_UNICODE ON)
set(wxWidgets_USE_STATIC OFF)
find_package(wxWidgets COMPONENTS core base QUIET)
if(wxWidgets_FOUND)
    message(STATUS "wxWidgets found! Building demo subproject targets...")
    message(STATUS "wxWidgets libraries: ${wxWidgets_LIBRARIES}")
    message(STATUS "wxWidgets definitions: ${wxWidgets_DEFINITIONS}")
    if(wxWidgets_CXX_FLAGS)
        separate_arguments(wxWidgets_CXX_FLAGS_LIST NATIVE_COMMAND "${wxWidgets_CXX_FLAGS}")
    endif()
else()
    message(STATUS "wxWidgets not found. Skipping demo targets that require wxWidgets.")
endif()

include("${EXAMPLE_ROOT}/SkiaRuntimeSources.cmake")

add_subdirectory(demo)
add_subdirectory(ported_skia_compare)

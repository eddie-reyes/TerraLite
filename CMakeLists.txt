cmake_minimum_required (VERSION 3.11)
project ("TerraLite")

set(CMAKE_CXX_STANDARD 23)

# Generate compile_commands.json
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(TERRALITE_BUILD_GUI "Build the OpenGL desktop application" ON)
option(TERRALITE_BUILD_MPI "Build the MPI terrain generator" OFF)

include(CTest)
if (BUILD_TESTING)
    add_executable(TerraLiteNormalKernelTests tests/NormalKernelTests.cpp)
    target_include_directories(TerraLiteNormalKernelTests PRIVATE Core/Utils)
    add_test(NAME TerraLiteNormalKernelTests COMMAND TerraLiteNormalKernelTests)

    add_executable(TerraLiteCheckpointTests tests/CheckpointTests.cpp)
    target_include_directories(TerraLiteCheckpointTests PRIVATE Core/Parallel)
    add_test(NAME TerraLiteCheckpointTests COMMAND TerraLiteCheckpointTests)
endif()

if (TERRALITE_BUILD_GUI)
    include(Dependencies.cmake)
    add_subdirectory(Core)
endif()

if (TERRALITE_BUILD_MPI)
    find_package(MPI REQUIRED COMPONENTS CXX)

    if (NOT TARGET glm::glm)
        find_package(glm 1.0.3 QUIET)
        if (NOT glm_FOUND)
            include(FetchContent)
            FetchContent_Declare(
                glm
                DOWNLOAD_EXTRACT_TIMESTAMP OFF
                URL https://github.com/g-truc/glm/archive/refs/tags/1.0.3.zip
            )
            FetchContent_MakeAvailable(glm)
        endif()
    endif()

    add_executable(TerraLiteMPI
        Core/Parallel/TerrainMPI.cpp
        Core/Parallel/CheckpointFile.h
        Core/Utils/DiamondSquareKernel.h
        Core/Utils/ErosionKernel.h
        Core/Utils/MixedHeightKernel.h
        Core/Utils/NormalKernel.h
        Core/Utils/PerturbKernel.h
        Core/Utils/PerlinKernel.h
        Core/Utils/VoronoiKernel.h
        Core/Vendor/stb_image_write.cpp
    )

    target_link_libraries(TerraLiteMPI PRIVATE MPI::MPI_CXX glm::glm)
endif()

if (TERRALITE_BUILD_GUI)
    add_compile_definitions(GLFW_INCLUDE_NONE)
endif()
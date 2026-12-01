cmake_minimum_required (VERSION 3.11)
project ("TerraLite")

set(CMAKE_CXX_STANDARD 23)

# Generate compile_commands.json
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(TERRALITE_BUILD_GUI "Build the OpenGL desktop application" ON)
option(TERRALITE_BUILD_MPI "Build the MPI terrain generator" OFF)

if (TERRALITE_BUILD_GUI)
    include(Dependencies.cmake)
    add_subdirectory(Core)
endif()

if (TERRALITE_BUILD_MPI)
    find_package(MPI REQUIRED COMPONENTS CXX)

    add_executable(TerraLiteMPI
        Core/Parallel/TerrainMPI.cpp
        Core/Utils/VoronoiKernel.h
        Core/Vendor/stb_image_write.cpp
    )

    target_link_libraries(TerraLiteMPI PRIVATE MPI::MPI_CXX)
endif()

if (TERRALITE_BUILD_GUI)
    add_compile_definitions(GLFW_INCLUDE_NONE)
endif()
#include "../Core/Parallel/CheckpointFile.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    bool ExpectFailure(
        const std::filesystem::path& path,
        const TerraMPI::CheckpointConfiguration& configuration)
    {
        try
        {
            (void)TerraMPI::ReadCheckpoint(path, configuration);
        }
        catch (const std::exception&)
        {
            return true;
        }
        return false;
    }
}

int main()
{
    const auto uniquePart = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("terralite-checkpoint-test-" + std::to_string(uniquePart) + ".bin");

    TerraMPI::CheckpointConfiguration configuration;
    configuration.resolution = 2;
    configuration.algorithm = 3;
    configuration.seed = 23;
    configuration.amplitude = 0.5f;
    configuration.persistence = 0.666f;
    configuration.diamondSquareMix = 0.8f;
    configuration.voronoiMix = 0.2f;
    configuration.perturb = 1;
    configuration.perturbDisplacement = 0.25f;
    configuration.erosion = 1;
    configuration.erosionIterations = 10;
    configuration.erosionTalus = 4.0f;
    configuration.erosionStrength = 0.25f;

    TerraMPI::CheckpointSnapshot snapshot;
    snapshot.stage = TerraMPI::CheckpointStage::BaseComplete;
    snapshot.heights = {-0.5f, -0.125f, 0.125f, 0.5f};

    try
    {
        TerraMPI::WriteCheckpoint(path, configuration, snapshot);
        const auto loaded = TerraMPI::ReadCheckpoint(path, configuration);
        if (loaded.stage != snapshot.stage || loaded.heights != snapshot.heights)
            throw std::runtime_error("Checkpoint round-trip changed its contents.");

        snapshot.stage = TerraMPI::CheckpointStage::ErosionProgress;
        snapshot.completedErosionIterations = 5;
        snapshot.heights = {-0.4f, -0.1f, 0.1f, 0.4f};
        TerraMPI::WriteCheckpoint(path, configuration, snapshot);
        const auto replaced = TerraMPI::ReadCheckpoint(path, configuration);
        if (replaced.stage != snapshot.stage ||
            replaced.completedErosionIterations != 5 ||
            replaced.heights != snapshot.heights)
            throw std::runtime_error("Atomic checkpoint replacement changed its contents.");

        TerraMPI::CheckpointConfiguration mismatched = configuration;
        ++mismatched.seed;
        if (!ExpectFailure(path, mismatched))
            throw std::runtime_error("Checkpoint accepted a mismatched job configuration.");

        {
            std::fstream corrupt(path, std::ios::binary | std::ios::in | std::ios::out);
            if (!corrupt)
                throw std::runtime_error("Unable to open checkpoint for corruption test.");
            corrupt.seekg(-1, std::ios::end);
            char byte = 0;
            corrupt.read(&byte, 1);
            if (!corrupt)
                throw std::runtime_error("Unable to read checkpoint for corruption test.");
            byte ^= 0x5A;
            corrupt.seekp(-1, std::ios::end);
            corrupt.write(&byte, 1);
        }
        if (!ExpectFailure(path, configuration))
            throw std::runtime_error("Checkpoint accepted corrupted height data.");
    }
    catch (const std::exception& error)
    {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        std::cerr << error.what() << "\n";
        return 1;
    }

    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    return 0;
}

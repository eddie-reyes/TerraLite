#include "../Utils/DiamondSquareKernel.h"
#include "../Utils/ErosionKernel.h"
#include "../Utils/MixedHeightKernel.h"
#include "../Utils/NormalKernel.h"
#include "../Utils/PerturbKernel.h"
#include "../Utils/PerlinKernel.h"
#include "../Utils/VoronoiKernel.h"
#include "../Vendor/stb_image_write.h"
#include "CheckpointFile.h"

#include <mpi.h>

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

namespace
{
    enum class Algorithm
    {
        Voronoi,
        Perlin,
        DiamondSquare,
        Mixed
    };

    struct Options
    {
        int resolution = 512;
        int cellsPerAxis = 4;
        int pointsPerCell = 1;
        float amplitude = 0.5f;
        float persistence = 0.666f;
        float diamondSquareMix = 0.666f;
        float voronoiMix = 0.333f;
        Algorithm algorithm = Algorithm::Voronoi;
        unsigned long long seed = 1;
        std::string outputPath = "terrain_mpi.png";
        std::string normalOutputPath;
        bool perturb = false;
        float perturbDisplacement = 0.25f;
        bool erosion = false;
        int erosionIterations = 50;
        float erosionTalus = 4.0f;
        float erosionStrength = 0.25f;
        std::string checkpointPath;
        bool resume = false;
        int checkpointInterval = 5;
    };

    enum class ParseResult
    {
        Success,
        Help,
        Error
    };

    void PrintUsage(const char* executable)
    {
        std::cout
            << "Usage: " << executable
            << " [--algorithm voronoi|perlin|diamond-square|mixed] [--resolution N]"
            << " [--cells N] [--points-per-cell N] [--seed N]"
            << " [--amplitude N] [--persistence N] [--diamond-square-mix N]"
            << " [--voronoi-mix N] [--output path]"
            << " [--normal-output path] [--perturb]"
            << " [--erosion] [--erosion-iterations N] [--erosion-talus N]"
            << " [--erosion-strength N] [--perturb-displacement N]"
            << " [--checkpoint path] [--checkpoint-interval N] [--resume]\n"
            << "Defaults: algorithm=voronoi, resolution=512, cells=4, points-per-cell=1,"
            << " seed=1, amplitude=0.5, persistence=0.666,"
            << " mixed weights=0.666 diamond-square and 0.333 Voronoi,"
            << " output=terrain_mpi.png; normal output, perturbation, and erosion are optional;"
            << " perturb displacement=0.25, erosion iterations=50, talus=4, strength=0.25;"
            << " checkpoint interval=5 erosion iterations\n";
    }

    bool ParseInteger(const char* text, int& value)
    {
        const std::string input(text);
        const auto result = std::from_chars(input.data(), input.data() + input.size(), value);
        return result.ec == std::errc{} && result.ptr == input.data() + input.size();
    }

    bool ParseSeed(const char* text, unsigned long long& value)
    {
        const std::string input(text);
        const auto result = std::from_chars(input.data(), input.data() + input.size(), value);
        return result.ec == std::errc{} && result.ptr == input.data() + input.size();
    }

    bool ParseFloat(const char* text, float& value)
    {
        const std::string input(text);
        const auto result = std::from_chars(
            input.data(), input.data() + input.size(), value, std::chars_format::general);
        return result.ec == std::errc{} && result.ptr == input.data() + input.size() &&
            std::isfinite(value);
    }

    ParseResult ParseOptions(int argc, char** argv, Options& options)
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::string argument(argv[i]);
            if (argument == "--help" || argument == "-h")
                return ParseResult::Help;
            if (argument == "--perturb")
            {
                options.perturb = true;
                continue;
            }
            if (argument == "--erosion")
            {
                options.erosion = true;
                continue;
            }
            if (argument == "--resume")
            {
                options.resume = true;
                continue;
            }

            if (i + 1 >= argc)
            {
                std::cerr << "Missing value for " << argument << ".\n";
                return ParseResult::Error;
            }

            const char* value = argv[++i];
            if (argument == "--algorithm")
            {
                const std::string algorithm(value);
                if (algorithm == "voronoi")
                    options.algorithm = Algorithm::Voronoi;
                else if (algorithm == "perlin")
                    options.algorithm = Algorithm::Perlin;
                else if (algorithm == "diamond-square")
                    options.algorithm = Algorithm::DiamondSquare;
                else if (algorithm == "mixed")
                    options.algorithm = Algorithm::Mixed;
                else
                {
                    std::cerr << "Unknown algorithm: " << value
                              << ". Choose voronoi, perlin, diamond-square, or mixed.\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--resolution")
            {
                if (!ParseInteger(value, options.resolution))
                {
                    std::cerr << "Invalid resolution: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--cells")
            {
                if (!ParseInteger(value, options.cellsPerAxis))
                {
                    std::cerr << "Invalid cell count: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--points-per-cell")
            {
                if (!ParseInteger(value, options.pointsPerCell))
                {
                    std::cerr << "Invalid feature-point count: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--seed")
            {
                if (!ParseSeed(value, options.seed))
                {
                    std::cerr << "Invalid seed: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--amplitude")
            {
                if (!ParseFloat(value, options.amplitude))
                {
                    std::cerr << "Invalid amplitude: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--persistence")
            {
                if (!ParseFloat(value, options.persistence))
                {
                    std::cerr << "Invalid persistence: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--diamond-square-mix")
            {
                if (!ParseFloat(value, options.diamondSquareMix))
                {
                    std::cerr << "Invalid Diamond-square mix: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--voronoi-mix")
            {
                if (!ParseFloat(value, options.voronoiMix))
                {
                    std::cerr << "Invalid Voronoi mix: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--perturb-displacement")
            {
                if (!ParseFloat(value, options.perturbDisplacement))
                {
                    std::cerr << "Invalid perturbation displacement: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--erosion-iterations")
            {
                if (!ParseInteger(value, options.erosionIterations))
                {
                    std::cerr << "Invalid erosion iteration count: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--erosion-talus")
            {
                if (!ParseFloat(value, options.erosionTalus))
                {
                    std::cerr << "Invalid erosion talus: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--erosion-strength")
            {
                if (!ParseFloat(value, options.erosionStrength))
                {
                    std::cerr << "Invalid erosion strength: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--checkpoint")
            {
                options.checkpointPath = value;
                if (options.checkpointPath.empty())
                {
                    std::cerr << "Checkpoint path cannot be empty.\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--checkpoint-interval")
            {
                if (!ParseInteger(value, options.checkpointInterval))
                {
                    std::cerr << "Invalid checkpoint interval: " << value << ".\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--output")
            {
                options.outputPath = value;
                if (options.outputPath.empty())
                {
                    std::cerr << "Output path cannot be empty.\n";
                    return ParseResult::Error;
                }
            }
            else if (argument == "--normal-output")
            {
                options.normalOutputPath = value;
                if (options.normalOutputPath.empty())
                {
                    std::cerr << "Normal output path cannot be empty.\n";
                    return ParseResult::Error;
                }
            }
            else
            {
                std::cerr << "Unknown argument: " << argument << ".\n";
                return ParseResult::Error;
            }
        }

        if (options.resolution <= 0)
        {
            std::cerr << "Resolution must be positive.\n";
            return ParseResult::Error;
        }
        if (options.perturb && options.resolution < 2)
        {
            std::cerr << "Perturbation requires a resolution of at least two.\n";
            return ParseResult::Error;
        }
        if (options.perturbDisplacement < 0.0f || options.perturbDisplacement > 1.0f)
        {
            std::cerr << "Perturbation displacement must be between zero and one.\n";
            return ParseResult::Error;
        }
        if (options.erosionIterations < 1 || options.erosionIterations > 100)
        {
            std::cerr << "Erosion iterations must be between one and one hundred.\n";
            return ParseResult::Error;
        }
        if (options.checkpointInterval < 1 || options.checkpointInterval > 100)
        {
            std::cerr << "Checkpoint interval must be between one and one hundred.\n";
            return ParseResult::Error;
        }
        if (options.erosionTalus < 0.0f || options.erosionTalus > 16.0f)
        {
            std::cerr << "Erosion talus must be between zero and sixteen.\n";
            return ParseResult::Error;
        }
        if (options.erosionStrength < 0.0f || options.erosionStrength > 1.0f)
        {
            std::cerr << "Erosion strength must be between zero and one.\n";
            return ParseResult::Error;
        }

        const size_t resolution = static_cast<size_t>(options.resolution);
        if (resolution > static_cast<size_t>(INT_MAX) / resolution)
        {
            std::cerr << "Resolution is too large for MPI_Gatherv counts.\n";
            return ParseResult::Error;
        }

        const size_t vertexCount = resolution * resolution;
        if (vertexCount > INT_MAX)
        {
            std::cerr << "Resolution is too large for MPI_Gatherv counts.\n";
            return ParseResult::Error;
        }
        if (!options.normalOutputPath.empty() && vertexCount > INT_MAX / 3)
        {
            std::cerr << "Resolution is too large for MPI normal-map gather counts.\n";
            return ParseResult::Error;
        }

        if (options.diamondSquareMix < 0.0f || options.diamondSquareMix > 1.0f ||
            options.voronoiMix < 0.0f || options.voronoiMix > 1.0f)
        {
            std::cerr << "Mixed-algorithm weights must be between zero and one.\n";
            return ParseResult::Error;
        }
        if (options.algorithm == Algorithm::Mixed &&
            options.diamondSquareMix == 0.0f && options.voronoiMix == 0.0f)
        {
            std::cerr << "At least one mixed-algorithm weight must be non-zero.\n";
            return ParseResult::Error;
        }

        if (options.algorithm == Algorithm::Voronoi || options.algorithm == Algorithm::Mixed)
        {
            if (options.cellsPerAxis <= 0 || options.pointsPerCell <= 0)
            {
                std::cerr << "Cell and feature-point counts must be positive for Voronoi.\n";
                return ParseResult::Error;
            }

            const size_t cells = static_cast<size_t>(options.cellsPerAxis);
            const size_t pointsPerCell = static_cast<size_t>(options.pointsPerCell);
            if (cells > static_cast<size_t>(INT_MAX / 2) / cells ||
                pointsPerCell > static_cast<size_t>(INT_MAX / 2) / (cells * cells))
            {
                std::cerr << "Feature-point count is too large for MPI broadcasts.\n";
                return ParseResult::Error;
            }

            const size_t featureCount = cells * cells * pointsPerCell;
            if (featureCount < 2)
            {
                std::cerr << "At least two feature points are required to generate ridges.\n";
                return ParseResult::Error;
            }
        }
        if (options.algorithm == Algorithm::DiamondSquare ||
            options.algorithm == Algorithm::Mixed || options.perturb)
        {
            if ((options.algorithm == Algorithm::DiamondSquare ||
                 options.algorithm == Algorithm::Mixed) &&
                options.resolution < 2)
            {
                std::cerr << "Diamond-square resolution must be at least two.\n";
                return ParseResult::Error;
            }
            if (options.amplitude < 0.0f || options.amplitude > 1.0f ||
                options.persistence < 0.0f || options.persistence > 1.0f)
            {
                std::cerr << "Diamond-square amplitude and persistence must be between zero and one "
                             "when generating terrain or perturbation fields.\n";
                return ParseResult::Error;
            }
        }

        if (options.outputPath.size() > static_cast<size_t>(INT_MAX))
        {
            std::cerr << "Output path is too long.\n";
            return ParseResult::Error;
        }
        if (options.normalOutputPath.size() > static_cast<size_t>(INT_MAX))
        {
            std::cerr << "Normal output path is too long.\n";
            return ParseResult::Error;
        }
        if (options.checkpointPath.size() > static_cast<size_t>(INT_MAX))
        {
            std::cerr << "Checkpoint path is too long.\n";
            return ParseResult::Error;
        }
        if (options.resume && options.checkpointPath.empty())
        {
            std::cerr << "--resume requires --checkpoint.\n";
            return ParseResult::Error;
        }
        if (!options.checkpointPath.empty() &&
            (options.checkpointPath == options.outputPath ||
             options.checkpointPath == options.normalOutputPath))
        {
            std::cerr << "Checkpoint and image output paths must be different.\n";
            return ParseResult::Error;
        }
        if (!options.normalOutputPath.empty() && options.normalOutputPath == options.outputPath)
        {
            std::cerr << "Heightmap and normal-map output paths must be different.\n";
            return ParseResult::Error;
        }

        return ParseResult::Success;
    }

    TerraMPI::CheckpointConfiguration MakeCheckpointConfiguration(const Options& options)
    {
        TerraMPI::CheckpointConfiguration configuration;
        configuration.resolution = options.resolution;
        configuration.cellsPerAxis = options.cellsPerAxis;
        configuration.pointsPerCell = options.pointsPerCell;
        configuration.algorithm = static_cast<int>(options.algorithm);
        configuration.seed = options.seed;
        configuration.amplitude = options.amplitude;
        configuration.persistence = options.persistence;
        configuration.diamondSquareMix = options.diamondSquareMix;
        configuration.voronoiMix = options.voronoiMix;
        configuration.perturb = options.perturb ? 1U : 0U;
        configuration.perturbDisplacement = options.perturbDisplacement;
        configuration.erosion = options.erosion ? 1U : 0U;
        configuration.erosionIterations = options.erosionIterations;
        configuration.erosionTalus = options.erosionTalus;
        configuration.erosionStrength = options.erosionStrength;
        return configuration;
    }

    int SaveCheckpointCollectively(
        const Options& options,
        const TerraMPI::CheckpointConfiguration& configuration,
        TerraMPI::CheckpointSnapshot& snapshot,
        int rank)
    {
        if (options.checkpointPath.empty())
            return 0;

        int status = 0;
        if (rank == 0)
        {
            try
            {
                TerraMPI::WriteCheckpoint(options.checkpointPath, configuration, snapshot);
                std::cout << "Checkpoint saved: " << options.checkpointPath << "\n";
                std::vector<float>().swap(snapshot.heights);
            }
            catch (const std::exception& error)
            {
                std::cerr << "Failed to write checkpoint: " << error.what() << "\n";
                status = 1;
            }
        }
        MPI_Bcast(&status, 1, MPI_INT, 0, MPI_COMM_WORLD);
        return status;
    }

    bool WritePngAtomically(
        const std::string& path,
        int width,
        int height,
        int components,
        const void* pixels,
        int stride)
    {
        const std::filesystem::path destination(path);
        const std::filesystem::path temporary =
            TerraMPI::CheckpointDetail::TemporaryPath(destination);
        try
        {
            if (stbi_write_png(
                    temporary.string().c_str(),
                    width,
                    height,
                    components,
                    pixels,
                    stride) == 0)
            {
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                return false;
            }
            TerraMPI::CheckpointDetail::ReplaceFileAtomically(temporary, destination);
            return true;
        }
        catch (...)
        {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            throw;
        }
    }

    int LoadCheckpointCollectively(
        const Options& options,
        const TerraMPI::CheckpointConfiguration& configuration,
        size_t heightCount,
        TerraMPI::CheckpointSnapshot& snapshot,
        int rank)
    {
        int status = 0;
        if (rank == 0)
        {
            try
            {
                snapshot = TerraMPI::ReadCheckpoint(options.checkpointPath, configuration);
                if (snapshot.stage == TerraMPI::CheckpointStage::ErosionProgress &&
                    (!options.erosion ||
                     snapshot.completedErosionIterations > options.erosionIterations))
                {
                    throw std::runtime_error(
                        "Checkpoint erosion progress is incompatible with this run.");
                }
                if (snapshot.stage == TerraMPI::CheckpointStage::PerturbComplete &&
                    !options.perturb)
                {
                    throw std::runtime_error(
                        "Checkpoint perturbation stage is incompatible with this run.");
                }
            }
            catch (const std::exception& error)
            {
                std::cerr << "Failed to resume checkpoint: " << error.what() << "\n";
                status = 1;
            }
        }

        MPI_Bcast(&status, 1, MPI_INT, 0, MPI_COMM_WORLD);
        if (status != 0)
            return status;

        int progress[2]{};
        if (rank == 0)
        {
            progress[0] = static_cast<int>(snapshot.stage);
            progress[1] = snapshot.completedErosionIterations;
        }
        MPI_Bcast(progress, 2, MPI_INT, 0, MPI_COMM_WORLD);

        if (rank != 0)
            snapshot.heights.resize(heightCount);
        MPI_Bcast(snapshot.heights.data(), static_cast<int>(heightCount), MPI_FLOAT, 0, MPI_COMM_WORLD);
        snapshot.stage = static_cast<TerraMPI::CheckpointStage>(progress[0]);
        snapshot.completedErosionIterations = progress[1];
        return 0;
    }

    std::vector<float> GenerateDistributedDiamondSquare(
        int resolution,
        float amplitude,
        float persistence,
        unsigned long long seed,
        int rank,
        int firstRow,
        int localRowCount,
        const std::vector<int>& valueCounts,
        const std::vector<int>& valueDisplacements)
    {
        std::vector<float> heights =
            Terrain::InitializeDiamondSquareHeightMap(resolution, seed);

        auto synchronizeRows = [&]()
        {
            const auto rowBegin = heights.begin() + valueDisplacements[rank];
            std::vector<float> localRows(rowBegin, rowBegin + valueCounts[rank]);
            MPI_Allgatherv(
                localRows.data(),
                valueCounts[rank],
                MPI_FLOAT,
                heights.data(),
                valueCounts.data(),
                valueDisplacements.data(),
                MPI_FLOAT,
                MPI_COMM_WORLD);
        };

        int step = resolution;
        int stage = 0;
        while (step >= 1)
        {
            Terrain::ApplyDiamondStepRows(
                heights, resolution, firstRow, localRowCount,
                step, amplitude, seed, stage);
            synchronizeRows();

            Terrain::ApplySquareStepRows(
                heights, resolution, firstRow, localRowCount,
                step, amplitude, seed, stage);
            synchronizeRows();

            amplitude *= persistence;
            step /= 2;
            ++stage;
        }

        return heights;
    }

    int Run(int argc, char** argv, int rank, int processCount)
    {
        Options options;
        int parseStatus = static_cast<int>(ParseResult::Success);
        if (rank == 0)
            parseStatus = static_cast<int>(ParseOptions(argc, argv, options));

        MPI_Bcast(&parseStatus, 1, MPI_INT, 0, MPI_COMM_WORLD);
        if (parseStatus != static_cast<int>(ParseResult::Success))
        {
            if (rank == 0)
                PrintUsage(argv[0]);
            return parseStatus == static_cast<int>(ParseResult::Help) ? 0 : 2;
        }

        int config[9]{};
        float parameters[7]{};
        unsigned long long seed = 0;
        int outputPathLength = 0;
        int normalOutputPathLength = 0;
        int checkpointPathLength = 0;
        if (rank == 0)
        {
            config[0] = options.resolution;
            config[1] = options.cellsPerAxis;
            config[2] = options.pointsPerCell;
            config[3] = static_cast<int>(options.algorithm);
            config[4] = options.perturb ? 1 : 0;
            config[5] = options.erosion ? 1 : 0;
            config[6] = options.erosionIterations;
            config[7] = options.checkpointInterval;
            config[8] = options.resume ? 1 : 0;
            parameters[0] = options.amplitude;
            parameters[1] = options.persistence;
            parameters[2] = options.perturbDisplacement;
            parameters[3] = options.erosionTalus;
            parameters[4] = options.erosionStrength;
            parameters[5] = options.diamondSquareMix;
            parameters[6] = options.voronoiMix;
            seed = options.seed;
            outputPathLength = static_cast<int>(options.outputPath.size());
            normalOutputPathLength = static_cast<int>(options.normalOutputPath.size());
            checkpointPathLength = static_cast<int>(options.checkpointPath.size());
        }

        MPI_Bcast(config, 9, MPI_INT, 0, MPI_COMM_WORLD);
        MPI_Bcast(parameters, 7, MPI_FLOAT, 0, MPI_COMM_WORLD);
        MPI_Bcast(&seed, 1, MPI_UNSIGNED_LONG_LONG, 0, MPI_COMM_WORLD);
        MPI_Bcast(&outputPathLength, 1, MPI_INT, 0, MPI_COMM_WORLD);
        MPI_Bcast(&normalOutputPathLength, 1, MPI_INT, 0, MPI_COMM_WORLD);
        MPI_Bcast(&checkpointPathLength, 1, MPI_INT, 0, MPI_COMM_WORLD);

        if (rank != 0)
            options.outputPath.resize(outputPathLength);
        MPI_Bcast(options.outputPath.data(), outputPathLength, MPI_CHAR, 0, MPI_COMM_WORLD);
        if (rank != 0)
            options.normalOutputPath.resize(normalOutputPathLength);
        if (normalOutputPathLength > 0)
        {
            MPI_Bcast(
                options.normalOutputPath.data(),
                normalOutputPathLength,
                MPI_CHAR,
                0,
                MPI_COMM_WORLD);
        }
        if (rank != 0)
            options.checkpointPath.resize(checkpointPathLength);
        if (checkpointPathLength > 0)
        {
            MPI_Bcast(
                options.checkpointPath.data(),
                checkpointPathLength,
                MPI_CHAR,
                0,
                MPI_COMM_WORLD);
        }

        options.resolution = config[0];
        options.cellsPerAxis = config[1];
        options.pointsPerCell = config[2];
        options.algorithm = static_cast<Algorithm>(config[3]);
        options.perturb = config[4] != 0;
        options.erosion = config[5] != 0;
        options.erosionIterations = config[6];
        options.checkpointInterval = config[7];
        options.resume = config[8] != 0;
        options.amplitude = parameters[0];
        options.persistence = parameters[1];
        options.perturbDisplacement = parameters[2];
        options.erosionTalus = parameters[3];
        options.erosionStrength = parameters[4];
        options.diamondSquareMix = parameters[5];
        options.voronoiMix = parameters[6];
        options.seed = seed;

        std::vector<float> features;
        if (options.algorithm == Algorithm::Voronoi || options.algorithm == Algorithm::Mixed)
        {
            const size_t featureCount =
                static_cast<size_t>(options.cellsPerAxis) * options.cellsPerAxis * options.pointsPerCell;
            if (rank == 0)
            {
                features = Terrain::GenerateVoronoiFeaturePoints(
                    options.resolution, options.cellsPerAxis, options.pointsPerCell, options.seed);
            }
            else
            {
                features.resize(featureCount * 2);
            }
            MPI_Bcast(features.data(), static_cast<int>(features.size()), MPI_FLOAT, 0, MPI_COMM_WORLD);
        }

        std::vector<int> rowCounts(processCount);
        std::vector<int> rowStarts(processCount);
        std::vector<int> valueCounts(processCount);
        std::vector<int> valueDisplacements(processCount);

        int nextRow = 0;
        for (int process = 0; process < processCount; ++process)
        {
            rowCounts[process] = options.resolution / processCount +
                (process < options.resolution % processCount ? 1 : 0);
            rowStarts[process] = nextRow;
            valueCounts[process] = rowCounts[process] * options.resolution;
            valueDisplacements[process] = nextRow * options.resolution;
            nextRow += rowCounts[process];
        }

        const int localRowCount = rowCounts[rank];
        const size_t heightCount =
            static_cast<size_t>(options.resolution) * options.resolution;
        const TerraMPI::CheckpointConfiguration checkpointConfiguration =
            MakeCheckpointConfiguration(options);
        TerraMPI::CheckpointSnapshot checkpointSnapshot;
        TerraMPI::CheckpointStage completedStage = TerraMPI::CheckpointStage::BaseComplete;
        int completedErosionIterations = 0;
        std::vector<float> heights;
        if (options.resume)
        {
            if (LoadCheckpointCollectively(
                    options,
                    checkpointConfiguration,
                    heightCount,
                    checkpointSnapshot,
                    rank) != 0)
                return 1;
            heights = std::move(checkpointSnapshot.heights);
            completedStage = checkpointSnapshot.stage;
            completedErosionIterations = checkpointSnapshot.completedErosionIterations;
        }

        MPI_Barrier(MPI_COMM_WORLD);
        const double startTime = MPI_Wtime();
        if (!options.resume)
        {
            if (options.algorithm == Algorithm::DiamondSquare)
            {
                heights = GenerateDistributedDiamondSquare(
                    options.resolution,
                    options.amplitude,
                    options.persistence,
                    options.seed,
                    rank,
                    rowStarts[rank],
                    localRowCount,
                    valueCounts,
                    valueDisplacements);
            }
            else if (options.algorithm == Algorithm::Mixed)
            {
                heights = GenerateDistributedDiamondSquare(
                    options.resolution,
                    options.amplitude,
                    options.persistence,
                    options.seed,
                    rank,
                    rowStarts[rank],
                    localRowCount,
                    valueCounts,
                    valueDisplacements);

                const std::vector<float> localVoronoiHeights = Terrain::ComputeVoronoiRows(
                    options.resolution,
                    features,
                    rowStarts[rank],
                    localRowCount);
                std::vector<float> voronoiHeights(heightCount);
                MPI_Allgatherv(
                    localVoronoiHeights.data(),
                    valueCounts[rank],
                    MPI_FLOAT,
                    voronoiHeights.data(),
                    valueCounts.data(),
                    valueDisplacements.data(),
                    MPI_FLOAT,
                    MPI_COMM_WORLD);

                Terrain::NormalizeHeightMap(heights);
                Terrain::NormalizeHeightMap(voronoiHeights);
                const std::vector<float> localMixedHeights = Terrain::MixHeightRows(
                    heights,
                    voronoiHeights,
                    options.resolution,
                    rowStarts[rank],
                    localRowCount,
                    options.diamondSquareMix,
                    options.voronoiMix);
                MPI_Allgatherv(
                    localMixedHeights.data(),
                    valueCounts[rank],
                    MPI_FLOAT,
                    heights.data(),
                    valueCounts.data(),
                    valueDisplacements.data(),
                    MPI_FLOAT,
                    MPI_COMM_WORLD);
                Terrain::NormalizeHeightMap(heights);
            }
            else
            {
                std::vector<float> localHeights = options.algorithm == Algorithm::Voronoi
                    ? Terrain::ComputeVoronoiRows(options.resolution, features, rowStarts[rank], localRowCount)
                    : Terrain::ComputePerlinRows(options.resolution, rowStarts[rank], localRowCount);

                if (rank == 0)
                    heights.resize(static_cast<size_t>(options.resolution) * options.resolution);

                MPI_Gatherv(
                    localHeights.data(),
                    valueCounts[rank],
                    MPI_FLOAT,
                    rank == 0 ? heights.data() : nullptr,
                    rank == 0 ? valueCounts.data() : nullptr,
                    rank == 0 ? valueDisplacements.data() : nullptr,
                    MPI_FLOAT,
                    0,
                    MPI_COMM_WORLD);
            }
        }
        MPI_Barrier(MPI_COMM_WORLD);

        double computeAndCommunicationSeconds = 0.0;
        if (rank == 0)
        {
            computeAndCommunicationSeconds = MPI_Wtime() - startTime;
            if (!options.resume && options.algorithm != Algorithm::Mixed)
                Terrain::NormalizeHeightMap(heights);
        }

        if (!options.resume)
        {
            checkpointSnapshot.stage = TerraMPI::CheckpointStage::BaseComplete;
            checkpointSnapshot.completedErosionIterations = 0;
            if (rank == 0 && !options.checkpointPath.empty())
                checkpointSnapshot.heights = heights;
            if (SaveCheckpointCollectively(
                    options, checkpointConfiguration, checkpointSnapshot, rank) != 0)
                return 1;
        }

        auto broadcastHeights = [&]()
        {
            if (rank != 0)
                heights.resize(heightCount);
            MPI_Bcast(heights.data(), static_cast<int>(heightCount), MPI_FLOAT, 0, MPI_COMM_WORLD);
        };

        double perturbComputeAndCommunicationSeconds = 0.0;
        if (options.perturb && completedStage == TerraMPI::CheckpointStage::BaseComplete)
        {
            const double perturbStartTime = MPI_Wtime();
            broadcastHeights();

            const unsigned long long noiseXSeed =
                Terrain::MixDiamondSquareKey(options.seed ^ 0x7065727475726258ULL);
            const unsigned long long noiseYSeed =
                Terrain::MixDiamondSquareKey(options.seed ^ 0x7065727475726259ULL);
            std::vector<float> noiseX = GenerateDistributedDiamondSquare(
                options.resolution,
                options.amplitude,
                options.persistence,
                noiseXSeed,
                rank,
                rowStarts[rank],
                localRowCount,
                valueCounts,
                valueDisplacements);
            std::vector<float> noiseY = GenerateDistributedDiamondSquare(
                options.resolution,
                options.amplitude,
                options.persistence,
                noiseYSeed,
                rank,
                rowStarts[rank],
                localRowCount,
                valueCounts,
                valueDisplacements);
            Terrain::NormalizeHeightMap(noiseX);
            Terrain::NormalizeHeightMap(noiseY);

            const float maximumDisplacement =
                options.perturbDisplacement * options.resolution * 0.5f;
            const std::vector<float> localHeights = Terrain::ComputePerturbedRows(
                heights,
                noiseX,
                noiseY,
                options.resolution,
                rowStarts[rank],
                localRowCount,
                maximumDisplacement);
            MPI_Allgatherv(
                localHeights.data(),
                valueCounts[rank],
                MPI_FLOAT,
                heights.data(),
                valueCounts.data(),
                valueDisplacements.data(),
                MPI_FLOAT,
                MPI_COMM_WORLD);
            Terrain::NormalizeHeightMap(heights);
            MPI_Barrier(MPI_COMM_WORLD);
            if (rank == 0)
                perturbComputeAndCommunicationSeconds = MPI_Wtime() - perturbStartTime;
            completedStage = TerraMPI::CheckpointStage::PerturbComplete;
            checkpointSnapshot.stage = completedStage;
            checkpointSnapshot.completedErosionIterations = 0;
            if (rank == 0 && !options.checkpointPath.empty())
                checkpointSnapshot.heights = heights;
            if (SaveCheckpointCollectively(
                    options, checkpointConfiguration, checkpointSnapshot, rank) != 0)
                return 1;
        }

        double erosionComputeAndCommunicationSeconds = 0.0;
        if (options.erosion && completedStage != TerraMPI::CheckpointStage::PipelineComplete)
        {
            const double erosionStartTime = MPI_Wtime();
            broadcastHeights();
            const float talus = options.erosionTalus * 0.5f /
                static_cast<float>(options.resolution);
            std::vector<float> transferAmounts(heightCount);
            std::vector<unsigned char> transferDirections(heightCount);
            std::vector<float> nextHeights(heightCount);

            for (int iteration = completedErosionIterations;
                 iteration < options.erosionIterations;
                 ++iteration)
            {
                const Terrain::ErosionTransfers localTransfers =
                    Terrain::ComputeErosionTransfersRows(
                        heights,
                        options.resolution,
                        rowStarts[rank],
                        localRowCount,
                        talus,
                        options.erosionStrength);
                MPI_Allgatherv(
                    localTransfers.amounts.data(),
                    valueCounts[rank],
                    MPI_FLOAT,
                    transferAmounts.data(),
                    valueCounts.data(),
                    valueDisplacements.data(),
                    MPI_FLOAT,
                    MPI_COMM_WORLD);
                MPI_Allgatherv(
                    localTransfers.directions.data(),
                    valueCounts[rank],
                    MPI_UNSIGNED_CHAR,
                    transferDirections.data(),
                    valueCounts.data(),
                    valueDisplacements.data(),
                    MPI_UNSIGNED_CHAR,
                    MPI_COMM_WORLD);

                const std::vector<float> localHeights = Terrain::ApplyErosionRows(
                    heights,
                    transferAmounts,
                    transferDirections,
                    options.resolution,
                    rowStarts[rank],
                    localRowCount);
                MPI_Allgatherv(
                    localHeights.data(),
                    valueCounts[rank],
                    MPI_FLOAT,
                    nextHeights.data(),
                    valueCounts.data(),
                    valueDisplacements.data(),
                    MPI_FLOAT,
                    MPI_COMM_WORLD);
                heights.swap(nextHeights);

                completedErosionIterations = iteration + 1;
                if (completedErosionIterations % options.checkpointInterval == 0 ||
                    completedErosionIterations == options.erosionIterations)
                {
                    checkpointSnapshot.stage = TerraMPI::CheckpointStage::ErosionProgress;
                    checkpointSnapshot.completedErosionIterations = completedErosionIterations;
                    if (rank == 0 && !options.checkpointPath.empty())
                        checkpointSnapshot.heights = heights;
                    if (SaveCheckpointCollectively(
                            options, checkpointConfiguration, checkpointSnapshot, rank) != 0)
                        return 1;
                }
            }

            Terrain::NormalizeHeightMap(heights);
            MPI_Barrier(MPI_COMM_WORLD);
            if (rank == 0)
                erosionComputeAndCommunicationSeconds = MPI_Wtime() - erosionStartTime;
        }

        if (completedStage != TerraMPI::CheckpointStage::PipelineComplete)
        {
            checkpointSnapshot.stage = TerraMPI::CheckpointStage::PipelineComplete;
            checkpointSnapshot.completedErosionIterations = 0;
            if (rank == 0 && !options.checkpointPath.empty())
                checkpointSnapshot.heights = heights;
            if (SaveCheckpointCollectively(
                    options, checkpointConfiguration, checkpointSnapshot, rank) != 0)
                return 1;
            completedStage = TerraMPI::CheckpointStage::PipelineComplete;
        }

        std::vector<float> normals;
        double normalComputeAndCommunicationSeconds = 0.0;
        if (!options.normalOutputPath.empty())
        {
            const double normalStartTime = MPI_Wtime();
            broadcastHeights();

            std::vector<int> normalCounts(processCount);
            std::vector<int> normalDisplacements(processCount);
            for (int process = 0; process < processCount; ++process)
            {
                normalCounts[process] = valueCounts[process] * 3;
                normalDisplacements[process] = valueDisplacements[process] * 3;
            }

            std::vector<float> localNormals = Terrain::ComputeNormalRows(
                heights,
                options.resolution,
                rowStarts[rank],
                localRowCount,
                4.0f / options.resolution);
            if (rank == 0)
                normals.resize(heightCount * 3);

            MPI_Gatherv(
                localNormals.data(),
                normalCounts[rank],
                MPI_FLOAT,
                rank == 0 ? normals.data() : nullptr,
                rank == 0 ? normalCounts.data() : nullptr,
                rank == 0 ? normalDisplacements.data() : nullptr,
                MPI_FLOAT,
                0,
                MPI_COMM_WORLD);
            MPI_Barrier(MPI_COMM_WORLD);
            if (rank == 0)
                normalComputeAndCommunicationSeconds = MPI_Wtime() - normalStartTime;
        }

        int outputStatus = 0;
        if (rank == 0)
        {
            std::vector<unsigned char> pixels(heights.size());
            for (size_t i = 0; i < heights.size(); ++i)
            {
                const float grayscale = std::clamp((heights[i] + 0.5f) * 255.0f, 0.0f, 255.0f);
                pixels[i] = static_cast<unsigned char>(grayscale + 0.5f);
            }

            try
            {
                if (!WritePngAtomically(
                        options.outputPath,
                        options.resolution,
                        options.resolution,
                        1,
                        pixels.data(),
                        options.resolution))
                {
                    std::cerr << "Failed to write heightmap: " << options.outputPath << ".\n";
                    outputStatus = 1;
                }
            }
            catch (const std::exception& error)
            {
                std::cerr << "Failed to write heightmap: " << error.what() << "\n";
                outputStatus = 1;
            }

            if (outputStatus == 0 && !options.normalOutputPath.empty())
            {
                std::vector<unsigned char> normalPixels(normals.size());
                for (size_t i = 0; i < normals.size(); ++i)
                {
                    const float encoded = std::clamp((normals[i] + 1.0f) * 127.5f, 0.0f, 255.0f);
                    normalPixels[i] = static_cast<unsigned char>(encoded + 0.5f);
                }

                try
                {
                    if (!WritePngAtomically(
                            options.normalOutputPath,
                            options.resolution,
                            options.resolution,
                            3,
                            normalPixels.data(),
                            options.resolution * 3))
                    {
                        std::cerr << "Failed to write normal map: "
                                  << options.normalOutputPath << ".\n";
                        outputStatus = 1;
                    }
                }
                catch (const std::exception& error)
                {
                    std::cerr << "Failed to write normal map: " << error.what() << "\n";
                    outputStatus = 1;
                }
            }

            if (outputStatus == 0)
            {
                std::cout << "Generated " << options.resolution << "x" << options.resolution
                          << (options.algorithm == Algorithm::Voronoi ? " Voronoi" :
                              options.algorithm == Algorithm::Perlin ? " Perlin" :
                              options.algorithm == Algorithm::DiamondSquare ? " Diamond-square" : " Mixed")
                          << " heightmap with " << processCount << " MPI ranks.\n"
                          << "Compute and communication time: " << computeAndCommunicationSeconds << " seconds.\n";
                if (!options.normalOutputPath.empty())
                    std::cout << "Normal compute and communication time: "
                              << normalComputeAndCommunicationSeconds << " seconds.\n"
                              << "Normal output: " << options.normalOutputPath << "\n";
                if (options.perturb)
                    std::cout << "Perturb compute and communication time: "
                              << perturbComputeAndCommunicationSeconds << " seconds.\n"
                              << "Perturb displacement: " << options.perturbDisplacement << "\n";
                if (options.erosion)
                    std::cout << "Erosion compute and communication time: "
                              << erosionComputeAndCommunicationSeconds << " seconds.\n"
                              << "Erosion iterations: " << options.erosionIterations << "\n"
                              << "Erosion talus: " << options.erosionTalus << "\n"
                              << "Erosion strength: " << options.erosionStrength << "\n";
                if (options.algorithm != Algorithm::Perlin)
                    std::cout << "Seed: " << options.seed << "\n";
                if (options.algorithm == Algorithm::DiamondSquare ||
                    options.algorithm == Algorithm::Mixed)
                {
                    std::cout << "Amplitude: " << options.amplitude << "\n"
                              << "Persistence: " << options.persistence << "\n";
                }
                if (options.algorithm == Algorithm::Mixed)
                    std::cout << "Diamond-square mix: " << options.diamondSquareMix << "\n"
                              << "Voronoi mix: " << options.voronoiMix << "\n";
                std::cout << "Output: " << options.outputPath << "\n";
            }
        }

        MPI_Bcast(&outputStatus, 1, MPI_INT, 0, MPI_COMM_WORLD);
        return outputStatus;
    }
}

int main(int argc, char** argv)
{
    MPI_Init(&argc, &argv);

    int rank = 0;
    int processCount = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &processCount);

    int result = 0;
    try
    {
        result = Run(argc, argv, rank, processCount);
    }
    catch (const std::exception& error)
    {
        std::cerr << "MPI rank " << rank << " failed: " << error.what() << "\n";
        MPI_Abort(MPI_COMM_WORLD, 1);
        result = 1;
    }

    MPI_Finalize();
    return result;
}

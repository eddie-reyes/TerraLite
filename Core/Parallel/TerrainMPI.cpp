#include "../Utils/DiamondSquareKernel.h"
#include "../Utils/NormalKernel.h"
#include "../Utils/PerlinKernel.h"
#include "../Utils/VoronoiKernel.h"
#include "../Vendor/stb_image_write.h"

#include <mpi.h>

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdint>
#include <exception>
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
        DiamondSquare
    };

    struct Options
    {
        int resolution = 512;
        int cellsPerAxis = 4;
        int pointsPerCell = 1;
        float amplitude = 0.5f;
        float persistence = 0.666f;
        Algorithm algorithm = Algorithm::Voronoi;
        unsigned long long seed = 1;
        std::string outputPath = "terrain_mpi.png";
        std::string normalOutputPath;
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
            << " [--algorithm voronoi|perlin|diamond-square] [--resolution N]"
            << " [--cells N] [--points-per-cell N] [--seed N]"
            << " [--amplitude N] [--persistence N] [--output path]"
            << " [--normal-output path]\n"
            << "Defaults: algorithm=voronoi, resolution=512, cells=4, points-per-cell=1,"
            << " seed=1, amplitude=0.5, persistence=0.666,"
            << " output=terrain_mpi.png; normal output is optional\n";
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
                else
                {
                    std::cerr << "Unknown algorithm: " << value
                              << ". Choose voronoi, perlin, or diamond-square.\n";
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

        if (options.algorithm == Algorithm::Voronoi)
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
        else if (options.algorithm == Algorithm::DiamondSquare)
        {
            if (options.resolution < 2)
            {
                std::cerr << "Diamond-square resolution must be at least two.\n";
                return ParseResult::Error;
            }
            if (options.amplitude < 0.0f || options.amplitude > 1.0f ||
                options.persistence < 0.0f || options.persistence > 1.0f)
            {
                std::cerr << "Diamond-square amplitude and persistence must be between zero and one.\n";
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
        if (!options.normalOutputPath.empty() && options.normalOutputPath == options.outputPath)
        {
            std::cerr << "Heightmap and normal-map output paths must be different.\n";
            return ParseResult::Error;
        }

        return ParseResult::Success;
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

        int config[4]{};
        float diamondSquareParameters[2]{};
        unsigned long long seed = 0;
        int outputPathLength = 0;
        int normalOutputPathLength = 0;
        if (rank == 0)
        {
            config[0] = options.resolution;
            config[1] = options.cellsPerAxis;
            config[2] = options.pointsPerCell;
            config[3] = static_cast<int>(options.algorithm);
            diamondSquareParameters[0] = options.amplitude;
            diamondSquareParameters[1] = options.persistence;
            seed = options.seed;
            outputPathLength = static_cast<int>(options.outputPath.size());
            normalOutputPathLength = static_cast<int>(options.normalOutputPath.size());
        }

        MPI_Bcast(config, 4, MPI_INT, 0, MPI_COMM_WORLD);
        MPI_Bcast(diamondSquareParameters, 2, MPI_FLOAT, 0, MPI_COMM_WORLD);
        MPI_Bcast(&seed, 1, MPI_UNSIGNED_LONG_LONG, 0, MPI_COMM_WORLD);
        MPI_Bcast(&outputPathLength, 1, MPI_INT, 0, MPI_COMM_WORLD);
        MPI_Bcast(&normalOutputPathLength, 1, MPI_INT, 0, MPI_COMM_WORLD);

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

        options.resolution = config[0];
        options.cellsPerAxis = config[1];
        options.pointsPerCell = config[2];
        options.algorithm = static_cast<Algorithm>(config[3]);
        options.amplitude = diamondSquareParameters[0];
        options.persistence = diamondSquareParameters[1];
        options.seed = seed;

        std::vector<float> features;
        if (options.algorithm == Algorithm::Voronoi)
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
        MPI_Barrier(MPI_COMM_WORLD);
        const double startTime = MPI_Wtime();
        std::vector<float> heights;
        if (options.algorithm == Algorithm::DiamondSquare)
        {
            heights = Terrain::InitializeDiamondSquareHeightMap(options.resolution, options.seed);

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

            int step = options.resolution;
            int stage = 0;
            float amplitude = options.amplitude;
            while (step >= 1)
            {
                Terrain::ApplyDiamondStepRows(
                    heights, options.resolution, rowStarts[rank], localRowCount,
                    step, amplitude, options.seed, stage);
                synchronizeRows();

                Terrain::ApplySquareStepRows(
                    heights, options.resolution, rowStarts[rank], localRowCount,
                    step, amplitude, options.seed, stage);
                synchronizeRows();

                amplitude *= options.persistence;
                step /= 2;
                ++stage;
            }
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
        MPI_Barrier(MPI_COMM_WORLD);

        double computeAndCommunicationSeconds = 0.0;
        if (rank == 0)
        {
            computeAndCommunicationSeconds = MPI_Wtime() - startTime;
            Terrain::NormalizeHeightMap(heights);
        }

        std::vector<float> normals;
        double normalComputeAndCommunicationSeconds = 0.0;
        if (!options.normalOutputPath.empty())
        {
            const double normalStartTime = MPI_Wtime();
            const size_t heightCount = static_cast<size_t>(options.resolution) * options.resolution;
            if (rank != 0)
                heights.resize(heightCount);
            MPI_Bcast(heights.data(), static_cast<int>(heightCount), MPI_FLOAT, 0, MPI_COMM_WORLD);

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

            if (stbi_write_png(
                    options.outputPath.c_str(),
                    options.resolution,
                    options.resolution,
                    1,
                    pixels.data(),
                    options.resolution) == 0)
            {
                std::cerr << "Failed to write heightmap: " << options.outputPath << ".\n";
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

                if (stbi_write_png(
                        options.normalOutputPath.c_str(),
                        options.resolution,
                        options.resolution,
                        3,
                        normalPixels.data(),
                        options.resolution * 3) == 0)
                {
                    std::cerr << "Failed to write normal map: " << options.normalOutputPath << ".\n";
                    outputStatus = 1;
                }
            }

            if (outputStatus == 0)
            {
                std::cout << "Generated " << options.resolution << "x" << options.resolution
                          << (options.algorithm == Algorithm::Voronoi ? " Voronoi" :
                              options.algorithm == Algorithm::Perlin ? " Perlin" : " Diamond-square")
                          << " heightmap with " << processCount << " MPI ranks.\n"
                          << "Compute and communication time: " << computeAndCommunicationSeconds << " seconds.\n";
                if (!options.normalOutputPath.empty())
                    std::cout << "Normal compute and communication time: "
                              << normalComputeAndCommunicationSeconds << " seconds.\n"
                              << "Normal output: " << options.normalOutputPath << "\n";
                if (options.algorithm != Algorithm::Perlin)
                    std::cout << "Seed: " << options.seed << "\n";
                if (options.algorithm == Algorithm::DiamondSquare)
                {
                    std::cout << "Amplitude: " << options.amplitude << "\n"
                              << "Persistence: " << options.persistence << "\n";
                }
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

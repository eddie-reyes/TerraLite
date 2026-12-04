#pragma once

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <type_traits>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace TerraMPI
{
    enum class CheckpointStage : std::uint32_t
    {
        BaseComplete = 1,
        PerturbComplete = 2,
        ErosionProgress = 3,
        PipelineComplete = 4
    };

    struct CheckpointConfiguration
    {
        std::int32_t resolution = 0;
        std::int32_t cellsPerAxis = 0;
        std::int32_t pointsPerCell = 0;
        std::int32_t algorithm = 0;
        std::uint64_t seed = 0;
        float amplitude = 0.0f;
        float persistence = 0.0f;
        float diamondSquareMix = 0.0f;
        float voronoiMix = 0.0f;
        std::uint32_t perturb = 0;
        float perturbDisplacement = 0.0f;
        std::uint32_t erosion = 0;
        std::int32_t erosionIterations = 0;
        float erosionTalus = 0.0f;
        float erosionStrength = 0.0f;
    };

    struct CheckpointSnapshot
    {
        CheckpointStage stage = CheckpointStage::BaseComplete;
        std::int32_t completedErosionIterations = 0;
        std::vector<float> heights;
    };

    namespace CheckpointDetail
    {
        constexpr std::array<char, 8> kMagic = {'T', 'L', 'M', 'P', 'I', 'C', 'K', 'P'};
        constexpr std::uint32_t kVersion = 1;
        constexpr std::uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
        constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

        template <typename T>
        void WriteValue(std::ofstream& output, const T& value)
        {
            static_assert(std::is_trivially_copyable<T>::value, "Checkpoint fields must be POD values.");
            output.write(reinterpret_cast<const char*>(&value), sizeof(T));
            if (!output)
                throw std::runtime_error("Failed while writing checkpoint data.");
        }

        template <typename T>
        T ReadValue(std::ifstream& input)
        {
            static_assert(std::is_trivially_copyable<T>::value, "Checkpoint fields must be POD values.");
            T value{};
            input.read(reinterpret_cast<char*>(&value), sizeof(T));
            if (!input)
                throw std::runtime_error("Checkpoint is truncated or unreadable.");
            return value;
        }

        void WriteConfiguration(std::ofstream& output, const CheckpointConfiguration& configuration)
        {
            WriteValue(output, configuration.resolution);
            WriteValue(output, configuration.cellsPerAxis);
            WriteValue(output, configuration.pointsPerCell);
            WriteValue(output, configuration.algorithm);
            WriteValue(output, configuration.seed);
            WriteValue(output, configuration.amplitude);
            WriteValue(output, configuration.persistence);
            WriteValue(output, configuration.diamondSquareMix);
            WriteValue(output, configuration.voronoiMix);
            WriteValue(output, configuration.perturb);
            WriteValue(output, configuration.perturbDisplacement);
            WriteValue(output, configuration.erosion);
            WriteValue(output, configuration.erosionIterations);
            WriteValue(output, configuration.erosionTalus);
            WriteValue(output, configuration.erosionStrength);
        }

        CheckpointConfiguration ReadConfiguration(std::ifstream& input)
        {
            CheckpointConfiguration configuration;
            configuration.resolution = ReadValue<std::int32_t>(input);
            configuration.cellsPerAxis = ReadValue<std::int32_t>(input);
            configuration.pointsPerCell = ReadValue<std::int32_t>(input);
            configuration.algorithm = ReadValue<std::int32_t>(input);
            configuration.seed = ReadValue<std::uint64_t>(input);
            configuration.amplitude = ReadValue<float>(input);
            configuration.persistence = ReadValue<float>(input);
            configuration.diamondSquareMix = ReadValue<float>(input);
            configuration.voronoiMix = ReadValue<float>(input);
            configuration.perturb = ReadValue<std::uint32_t>(input);
            configuration.perturbDisplacement = ReadValue<float>(input);
            configuration.erosion = ReadValue<std::uint32_t>(input);
            configuration.erosionIterations = ReadValue<std::int32_t>(input);
            configuration.erosionTalus = ReadValue<float>(input);
            configuration.erosionStrength = ReadValue<float>(input);
            return configuration;
        }

        bool SameConfiguration(
            const CheckpointConfiguration& left,
            const CheckpointConfiguration& right)
        {
            return left.resolution == right.resolution &&
                left.cellsPerAxis == right.cellsPerAxis &&
                left.pointsPerCell == right.pointsPerCell &&
                left.algorithm == right.algorithm &&
                left.seed == right.seed &&
                left.amplitude == right.amplitude &&
                left.persistence == right.persistence &&
                left.diamondSquareMix == right.diamondSquareMix &&
                left.voronoiMix == right.voronoiMix &&
                left.perturb == right.perturb &&
                left.perturbDisplacement == right.perturbDisplacement &&
                left.erosion == right.erosion &&
                left.erosionIterations == right.erosionIterations &&
                left.erosionTalus == right.erosionTalus &&
                left.erosionStrength == right.erosionStrength;
        }

        std::uint64_t ComputeChecksum(const std::vector<float>& values)
        {
            const auto* bytes = reinterpret_cast<const unsigned char*>(values.data());
            const std::size_t byteCount = values.size() * sizeof(float);
            std::uint64_t checksum = kFnvOffsetBasis;
            for (std::size_t index = 0; index < byteCount; ++index)
            {
                checksum ^= bytes[index];
                checksum *= kFnvPrime;
            }
            return checksum;
        }

        std::filesystem::path TemporaryPath(const std::filesystem::path& destination)
        {
            static std::atomic<std::uint64_t> sequence{0};
            const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
            return destination.string() + ".tmp." + std::to_string(ticks) + "." +
                std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
        }

        void ReplaceFileAtomically(
            const std::filesystem::path& temporary,
            const std::filesystem::path& destination)
        {
#ifdef _WIN32
            if (!MoveFileExW(
                    temporary.c_str(),
                    destination.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                throw std::system_error(
                    static_cast<int>(GetLastError()),
                    std::system_category(),
                    "Unable to atomically replace checkpoint file");
            }
#else
            if (std::rename(temporary.c_str(), destination.c_str()) != 0)
                throw std::system_error(errno, std::generic_category(), "Unable to replace checkpoint file");
#endif
        }

        void ValidateSnapshot(const CheckpointSnapshot& snapshot, std::size_t expectedCount)
        {
            const auto stage = static_cast<std::uint32_t>(snapshot.stage);
            if (stage < static_cast<std::uint32_t>(CheckpointStage::BaseComplete) ||
                stage > static_cast<std::uint32_t>(CheckpointStage::PipelineComplete))
                throw std::runtime_error("Checkpoint has an unknown pipeline stage.");

            if (snapshot.heights.size() != expectedCount)
                throw std::runtime_error("Checkpoint heightmap size does not match its resolution.");

            if (snapshot.stage == CheckpointStage::ErosionProgress)
            {
                if (snapshot.completedErosionIterations < 1)
                    throw std::runtime_error("Checkpoint erosion progress is invalid.");
            }
            else if (snapshot.completedErosionIterations != 0)
            {
                throw std::runtime_error("Checkpoint has unexpected erosion progress.");
            }
        }
    }

    inline void WriteCheckpoint(
        const std::filesystem::path& path,
        const CheckpointConfiguration& configuration,
        const CheckpointSnapshot& snapshot)
    {
        static_assert(std::numeric_limits<float>::is_iec559, "Checkpoints require IEEE-754 float values.");
        if (configuration.resolution <= 0)
            throw std::invalid_argument("Checkpoint resolution must be positive.");

        const std::size_t width = static_cast<std::size_t>(configuration.resolution);
        if (width > std::vector<float>().max_size() / width)
            throw std::length_error("Checkpoint heightmap is too large.");
        const std::size_t expectedCount = width * width;
        CheckpointDetail::ValidateSnapshot(snapshot, expectedCount);

        for (const float height : snapshot.heights)
        {
            if (!std::isfinite(height))
                throw std::runtime_error("Checkpoint contains a non-finite height value.");
        }

        const std::filesystem::path temporary = CheckpointDetail::TemporaryPath(path);
        try
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output)
                throw std::runtime_error("Unable to create checkpoint temporary file: " + temporary.string());

            output.write(
                CheckpointDetail::kMagic.data(),
                static_cast<std::streamsize>(CheckpointDetail::kMagic.size()));
            CheckpointDetail::WriteValue(output, CheckpointDetail::kVersion);
            CheckpointDetail::WriteConfiguration(output, configuration);
            CheckpointDetail::WriteValue(output, static_cast<std::uint32_t>(snapshot.stage));
            CheckpointDetail::WriteValue(output, snapshot.completedErosionIterations);
            CheckpointDetail::WriteValue(output, static_cast<std::uint64_t>(expectedCount));
            CheckpointDetail::WriteValue(output, CheckpointDetail::ComputeChecksum(snapshot.heights));

            output.write(
                reinterpret_cast<const char*>(snapshot.heights.data()),
                static_cast<std::streamsize>(snapshot.heights.size() * sizeof(float)));
            output.flush();
            if (!output)
                throw std::runtime_error("Failed while flushing checkpoint data.");
            output.close();
            if (!output)
                throw std::runtime_error("Failed while closing checkpoint data.");

            CheckpointDetail::ReplaceFileAtomically(temporary, path);
        }
        catch (...)
        {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            throw;
        }
    }

    inline CheckpointSnapshot ReadCheckpoint(
        const std::filesystem::path& path,
        const CheckpointConfiguration& expectedConfiguration)
    {
        static_assert(std::numeric_limits<float>::is_iec559, "Checkpoints require IEEE-754 float values.");
        std::ifstream input(path, std::ios::binary);
        if (!input)
            throw std::runtime_error("Unable to open checkpoint file: " + path.string());

        std::array<char, CheckpointDetail::kMagic.size()> magic{};
        input.read(magic.data(), static_cast<std::streamsize>(magic.size()));
        if (!input || magic != CheckpointDetail::kMagic)
            throw std::runtime_error("Checkpoint has an invalid signature.");

        const std::uint32_t version = CheckpointDetail::ReadValue<std::uint32_t>(input);
        if (version != CheckpointDetail::kVersion)
            throw std::runtime_error("Checkpoint format version is not supported.");

        const CheckpointConfiguration storedConfiguration =
            CheckpointDetail::ReadConfiguration(input);
        if (!CheckpointDetail::SameConfiguration(storedConfiguration, expectedConfiguration))
            throw std::runtime_error("Checkpoint settings do not match this run.");
        if (storedConfiguration.resolution <= 0)
            throw std::runtime_error("Checkpoint resolution is invalid.");

        CheckpointSnapshot snapshot;
        const std::uint32_t stage = CheckpointDetail::ReadValue<std::uint32_t>(input);
        snapshot.stage = static_cast<CheckpointStage>(stage);
        snapshot.completedErosionIterations =
            CheckpointDetail::ReadValue<std::int32_t>(input);
        const std::uint64_t storedCount = CheckpointDetail::ReadValue<std::uint64_t>(input);
        const std::uint64_t storedChecksum = CheckpointDetail::ReadValue<std::uint64_t>(input);

        const std::size_t width = static_cast<std::size_t>(storedConfiguration.resolution);
        if (width > std::vector<float>().max_size() / width)
            throw std::length_error("Checkpoint heightmap is too large.");
        const std::size_t expectedCount = width * width;
        if (storedCount != static_cast<std::uint64_t>(expectedCount))
            throw std::runtime_error("Checkpoint heightmap dimensions are invalid.");

        snapshot.heights.resize(expectedCount);
        input.read(
            reinterpret_cast<char*>(snapshot.heights.data()),
            static_cast<std::streamsize>(snapshot.heights.size() * sizeof(float)));
        if (!input)
            throw std::runtime_error("Checkpoint heightmap data is truncated.");
        CheckpointDetail::ValidateSnapshot(snapshot, expectedCount);
        if (input.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("Checkpoint contains unexpected trailing data.");
        if (CheckpointDetail::ComputeChecksum(snapshot.heights) != storedChecksum)
            throw std::runtime_error("Checkpoint heightmap checksum does not match.");

        for (const float height : snapshot.heights)
        {
            if (!std::isfinite(height))
                throw std::runtime_error("Checkpoint contains a non-finite height value.");
        }

        return snapshot;
    }
}

#include "ErosionKernel.h"
#include "MixedHeightKernel.h"
#include "NormalKernel.h"
#include "PerturbKernel.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace
{
    bool NearlyEqual(float left, float right)
    {
        return std::fabs(left - right) <= 1e-6f;
    }

    bool CheckNormal(
        const std::vector<float>& normals,
        size_t vertex,
        float expectedX,
        float expectedY,
        float expectedZ)
    {
        const size_t index = vertex * 3;
        return NearlyEqual(normals[index], expectedX) &&
            NearlyEqual(normals[index + 1], expectedY) &&
            NearlyEqual(normals[index + 2], expectedZ);
    }
}

int main()
{
    constexpr int resolution = 5;
    constexpr float sideLength = 0.8f;

    const std::vector<float> flatHeights(resolution * resolution, 2.0f);
    const std::vector<float> flatNormals =
        Terrain::ComputeNormalRows(flatHeights, resolution, 0, resolution, sideLength);
    for (size_t vertex = 0; vertex < flatHeights.size(); ++vertex)
    {
        if (!CheckNormal(flatNormals, vertex, 0.0f, 0.0f, 1.0f))
        {
            std::cerr << "Flat heightfield should produce upward-facing normals.\n";
            return 1;
        }
    }

    std::vector<float> slopeHeights(resolution * resolution);
    for (int y = 0; y < resolution; ++y)
    {
        for (int x = 0; x < resolution; ++x)
            slopeHeights[static_cast<size_t>(y) * resolution + x] = x * 0.25f + y * 0.5f;
    }

    const std::vector<float> fullNormals =
        Terrain::ComputeNormalRows(slopeHeights, resolution, 0, resolution, sideLength);
    const float interiorLength = std::sqrt(0.5f * 0.5f + 1.0f + sideLength * sideLength);
    if (!CheckNormal(
            fullNormals,
            2 * resolution + 2,
            0.5f / interiorLength,
            1.0f / interiorLength,
            sideLength / interiorLength))
    {
        std::cerr << "Interior slope normal is incorrect.\n";
        return 1;
    }

    const float edgeLength = std::sqrt(0.25f * 0.25f + 0.5f * 0.5f + sideLength * sideLength);
    if (!CheckNormal(
            fullNormals,
            0,
            0.25f / edgeLength,
            0.5f / edgeLength,
            sideLength / edgeLength))
    {
        std::cerr << "Edge normal should use the center height for missing neighbors.\n";
        return 1;
    }

    std::vector<float> partitionedNormals;
    const int rowStarts[] = {0, 2, 2, 3};
    const int rowCounts[] = {2, 0, 1, 2};
    for (size_t partition = 0; partition < 4; ++partition)
    {
        const std::vector<float> rows = Terrain::ComputeNormalRows(
            slopeHeights,
            resolution,
            rowStarts[partition],
            rowCounts[partition],
            sideLength);
        partitionedNormals.insert(partitionedNormals.end(), rows.begin(), rows.end());
    }

    if (partitionedNormals != fullNormals)
    {
        std::cerr << "Concatenated row partitions differ from full-field normals.\n";
        return 1;
    }

    const std::vector<float> diamondSquareHeights = {-0.5f, 0.5f, -0.5f, 0.5f};
    const std::vector<float> voronoiHeights = {0.5f, -0.5f, 0.5f, -0.5f};
    const std::vector<float> mixedHeights = Terrain::MixHeightRows(
        diamondSquareHeights, voronoiHeights, 2, 0, 2, 0.666f, 0.333f);
    if (!NearlyEqual(mixedHeights[0], -0.1665f) ||
        !NearlyEqual(mixedHeights[1], 0.1665f))
    {
        std::cerr << "Mixed heightfield weights were not applied correctly.\n";
        return 1;
    }
    const std::vector<float> firstMixedRow = Terrain::MixHeightRows(
        diamondSquareHeights, voronoiHeights, 2, 0, 1, 0.666f, 0.333f);
    const std::vector<float> secondMixedRow = Terrain::MixHeightRows(
        diamondSquareHeights, voronoiHeights, 2, 1, 1, 0.666f, 0.333f);
    if (firstMixedRow[0] != mixedHeights[0] ||
        secondMixedRow[0] != mixedHeights[2])
    {
        std::cerr << "Mixed height rows differ from full-field mixing.\n";
        return 1;
    }

    constexpr int stageResolution = 4;
    const int stageRowStarts[] = {0, 1, 1, 3};
    const int stageRowCounts[] = {1, 0, 2, 1};
    std::vector<float> stageHeights(stageResolution * stageResolution);
    std::vector<float> noiseX(stageResolution * stageResolution);
    std::vector<float> noiseY(stageResolution * stageResolution);
    for (size_t index = 0; index < stageHeights.size(); ++index)
    {
        stageHeights[index] = static_cast<float>((index * index + 3 * index) % 13) / 13.0f;
        noiseX[index] = static_cast<float>(static_cast<int>(index % 5) - 2) * 0.2f;
        noiseY[index] = static_cast<float>(static_cast<int>((index * 3) % 5) - 2) * 0.2f;
    }

    const std::vector<float> fullPerturbation = Terrain::ComputePerturbedRows(
        stageHeights, noiseX, noiseY, stageResolution, 0, stageResolution, 2.0f);
    std::vector<float> partitionedPerturbation;
    for (size_t partition = 0; partition < 4; ++partition)
    {
        const std::vector<float> rows = Terrain::ComputePerturbedRows(
            stageHeights,
            noiseX,
            noiseY,
            stageResolution,
            stageRowStarts[partition],
            stageRowCounts[partition],
            2.0f);
        partitionedPerturbation.insert(
            partitionedPerturbation.end(), rows.begin(), rows.end());
    }
    if (partitionedPerturbation != fullPerturbation)
    {
        std::cerr << "Concatenated perturbation rows differ from full-field output.\n";
        return 1;
    }

    const Terrain::ErosionTransfers fullTransfers =
        Terrain::ComputeErosionTransfersRows(
            stageHeights, stageResolution, 0, stageResolution, 1.0f, 0.25f);
    Terrain::ErosionTransfers partitionedTransfers;
    for (size_t partition = 0; partition < 4; ++partition)
    {
        const Terrain::ErosionTransfers rows = Terrain::ComputeErosionTransfersRows(
            stageHeights,
            stageResolution,
            stageRowStarts[partition],
            stageRowCounts[partition],
            1.0f,
            0.25f);
        partitionedTransfers.amounts.insert(
            partitionedTransfers.amounts.end(), rows.amounts.begin(), rows.amounts.end());
        partitionedTransfers.directions.insert(
            partitionedTransfers.directions.end(),
            rows.directions.begin(),
            rows.directions.end());
    }

    const std::vector<float> fullErosion = Terrain::ApplyErosionRows(
        stageHeights,
        fullTransfers.amounts,
        fullTransfers.directions,
        stageResolution,
        0,
        stageResolution);
    std::vector<float> partitionedErosion;
    for (size_t partition = 0; partition < 4; ++partition)
    {
        const std::vector<float> rows = Terrain::ApplyErosionRows(
            stageHeights,
            partitionedTransfers.amounts,
            partitionedTransfers.directions,
            stageResolution,
            stageRowStarts[partition],
            stageRowCounts[partition]);
        partitionedErosion.insert(partitionedErosion.end(), rows.begin(), rows.end());
    }
    if (partitionedErosion != fullErosion)
    {
        std::cerr << "Concatenated erosion rows differ from full-field output.\n";
        return 1;
    }

    float inputHeightSum = 0.0f;
    float outputHeightSum = 0.0f;
    for (size_t index = 0; index < stageHeights.size(); ++index)
    {
        inputHeightSum += stageHeights[index];
        outputHeightSum += fullErosion[index];
    }
    if (std::fabs(inputHeightSum - outputHeightSum) > 1e-5f)
    {
        std::cerr << "Snapshot erosion should conserve total height.\n";
        return 1;
    }

    return 0;
}

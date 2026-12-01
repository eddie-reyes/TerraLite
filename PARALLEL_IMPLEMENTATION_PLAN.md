# TerraLite Parallel and Distributed Implementation Plan

## Project fit

The instructor has approved TerraLite for the capstone. The project has six remotely accessible Ubuntu 24.04.4 LTS VMs with Open MPI and a host machinefile. The target is a genuinely distributed run across multiple nodes, with empirical performance results and recovery from a worker failure.

The current UI supports terrain resolutions up to 1024 x 1024. Profile the existing program before committing to the workload size or implementation scope; if a single generation is too short to benchmark reliably, add a repeatable batch mode for throughput measurements.

## Goals

- Establish a measured sequential baseline and identify the actual compute and memory bottlenecks.
- Partition terrain-generation work across cluster workers without redundant computation or data races.
- Keep OpenGL and UI operations on the coordinator process; workers perform CPU computation only.
- Demonstrate repeatable results, measured speedup, and safe recovery from a failed worker.
- Document cluster operations, monitoring, resource scheduling, and scale-out policy.

## Current computation and parallelization opportunities

Terrain construction, noise generation, erosion, and normal calculation are implemented primarily in `Core/Renderer/TerrainGeometry.cpp` and `Core/Utils/Noise.h`.

| Stage | Parallelization approach | Dependencies and correctness considerations |
|---|---|---|
| Voronoi ridges | Generate feature points once per job, then compute disjoint tiles of output vertices. | Each output vertex is independent after the feature set is fixed. Global height normalization requires a min/max reduction after tile results return. |
| Perlin noise | Compute disjoint tiles of output vertices. | Implemented with a shared per-vertex kernel and MPI row partitioning. Vertices are independent; MPI normalizes after gathering all tiles. |
| Mixed noise | Compute Diamond-square and Voronoi maps independently, then combine weighted rows. | Implemented as `--algorithm mixed`: Diamond-square phases and Voronoi rows are distributed, each map is normalized, and row outputs are mixed before optional post-processing. Defaults match GUI weights (`0.666` and `0.333`). |
| Perturbation | Read from an immutable source height field and write disjoint output rows. | Implemented as an optional MPI stage. Each rank generates the same seeded Diamond-square displacement fields through distributed phases, reads the replicated source field, and computes owned bilinear-sampled rows before synchronization and normalization. |
| Diamond-square | Compute disjoint row-owned points in each diamond or square phase, then synchronize the full height field between phases. | Implemented with deterministic coordinate-keyed perturbations and an `MPI_Allgatherv` after each phase. Every rank keeps a full read replica; only its owned rows are updated. This favors a simple, race-free first version over communication and memory efficiency. |
| Erosion | Use per-iteration input/output state and explicit transfer accumulation. | Implemented as an optional deterministic snapshot stage. Ranks calculate outgoing transfers for owned rows, gather amounts/directions, compute disjoint next-height rows, and synchronize before the next iteration. It is race-free but intentionally differs from the desktop's order-dependent in-place result. |
| Normals | Compute disjoint vertex rows after the height field is finalized. | Implemented as a shared central-difference kernel. When `--normal-output` is requested, ranks receive the normalized full height field, compute owned rows, and gather XYZ normals to rank 0 for RGB PNG encoding. A run produced correct RGB values; rank-count equivalence remains to be validated. |
| Mesh construction | Build or assemble vertex/index data on the coordinator. | OpenGL buffer creation and upload remain on the process owning the graphics context. |

`ApplyNoise` currently generates Diamond-square and Voronoi values before checking whether each feature is enabled. Record this behavior in baseline measurements and keep settings comparable between baseline and distributed runs. It may be optimized separately, but that change should be measured and not confused with distributed speedup.

## Proposed architecture

1. **MPI ranks:** Launch the same headless terrain executable on all six VMs with `mpirun` and the provided machinefile.
2. **Root rank:** Rank 0 parses job options, creates and broadcasts seeded Voronoi feature points when Voronoi or mixed mode is selected, gathers independent-stage results or coordinates Diamond-square synchronization, and writes the final heightmap and any requested normal map.
3. **Worker ranks:** Each rank computes a disjoint, balanced range of rows. Voronoi and Perlin return row blocks with `MPI_Gatherv`; mixed mode computes both seeded maps across ranks and mixes owned rows; Diamond-square synchronizes its replicated map with `MPI_Allgatherv` between phases. Optional post-processing and normals also use row ownership and MPI synchronization. Workers do not need an OpenGL context.
4. **GUI integration:** The existing desktop application remains separate and can import the generated grayscale PNG through its existing File > Open flow.
5. **Failure boundary:** Standard MPI jobs commonly abort if a rank or node disappears. Verify fault-tolerance support in the installed Open MPI build; if resilient MPI is unavailable, use checkpointed job restart or another explicitly approved recovery mechanism rather than claiming in-job rank recovery.

The preceding framework alternatives are historical; the selected implementation is Open MPI across the six Ubuntu VMs.

Docker Swarm is one possible deployment for coordinator and worker containers on the course VMs. MPI is another possible implementation option, but failure recovery after an MPI rank fails may require additional checkpointing or restarting the job. Choose the framework based on course requirements and available resources.

## Implementation phases

### 1. Profile and establish the baseline

- Profile a release build with an appropriate CPU profiler.
- Measure individual stages as well as end-to-end generation time.
- Record resolution, all generation settings, random seed, compiler/build configuration, hardware, and memory use.
- Repeat runs and report a stable summary, such as median and spread.
- Add a headless or batch benchmark path if needed to generate repeatable workloads without UI interaction.

### 2. Separate the compute kernel from the application

- Define a terrain-generation input containing resolution, settings, and seed.
- Make the compute path return a height field and any derived data without requiring GLFW, ImGui, or OpenGL.
- Preserve the current application as the coordinator and upload completed geometry on the graphics-context thread.
- Ensure that each job uses explicit, reproducible random state rather than shared global randomness.

### 3. Implement and validate tile-based work

- Start with a headless MPI Voronoi generator and validate its PNG output in the desktop app.
- Extend the shared row-tile kernel to Perlin, Diamond-square, mixed noise, perturbation, erosion, and normal calculation. These stages are implemented; a local WSL run produced byte-identical mixed height and normal outputs across one and six ranks with perturbation and erosion enabled. Multi-node cluster and broader rank-count validation remain.
- Define tile ownership so every output vertex is written exactly once.
- Handle global min/max normalization as a reduction.
- Add halos or full-field reads where sampling requires values outside a tile.
- Compare generated outputs against the sequential implementation using fixed inputs and seeds.
- Measure and optimize Diamond-square and post-processing communication; validate that the snapshot erosion model behaves as intended across rank counts.

### 4. Deploy the multi-node system

- Package the coordinator and worker runtime for the chosen cluster framework.
- Send jobs with stable IDs and return results tagged with the same job and tile identifiers.
- Make retries safe: a repeated task must not be applied twice to the assembled output.
- Measure communication, scheduling, and assembly overhead in addition to worker compute time.

### 5. Demonstrate resilience and operations

- Track task state and completed tiles; retry work assigned to an unavailable worker.
- During a run, intentionally stop a worker or interrupt its network connection.
- Demonstrate that incomplete work is reassigned, completed results remain valid, and the final height field is not published until complete.
- Define monitoring for worker health, queue depth, task duration, failures, memory, and coordinator progress.
- Document resource limits, scheduling, and when to scale workers in or out.

## Evaluation and success criteria

Compare the sequential baseline and distributed implementation with identical seeds, settings, resolutions, and output validation. Report:

- End-to-end generation time and throughput.
- Stage-level times and the fraction of time parallelized.
- Results across multiple worker counts, including the cost of communication and coordination.
- Memory use and resource configuration.
- Actual speedup, `T_sequential / T_distributed`, against the Amdahl's Law estimate:

  `S(N) = 1 / ((1 - P) + P / N)`

  where `P` is the measured parallelizable fraction and `N` is the effective number of workers or processing units used in the model. Explain why observed performance differs from the theoretical estimate.
- A recorded worker-failure demonstration showing that unfinished work is recovered without publishing incomplete or corrupted output.

The project is successful when it produces validated terrain across multiple nodes, demonstrates recovery during execution, and shows measured improvement over the sequential baseline. Local multithreading alone does not meet the distributed-system objective described in the rubric.

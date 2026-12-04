# TerraLite Parallel Architecture Breakdown

This document describes the parallel implementation on `experimental/parallel` as it exists today. It is intended as a technical reference for the capstone presentation. The MPI program is a headless, distributed heightmap generator with optional distributed normal-map generation and supervisor-driven checkpoint/restart; it is not yet a distributed version of the complete interactive terrain application.

## Presentation summary

TerraLite distributes terrain-height calculations across MPI ranks. Rank 0 reads the command-line configuration and coordinates the job; each rank owns a disjoint, contiguous set of image rows. Voronoi and Perlin rows are computed independently; Diamond-square synchronizes the height field after each dependent phase. The `mixed` base algorithm computes both Diamond-square and Voronoi in parallel, then mixes their row outputs before optional perturbation and erosion. Optional checkpoints let an external supervisor restart a failed MPI job and restore the last completed pipeline stage. Rank 0 writes a finalized grayscale PNG; when `--normal-output` is supplied, ranks compute normals from the final height field and rank 0 writes an RGB normal-map PNG.

## Slide-ready architecture diagrams

The SVGs below are sized for a 16:9 presentation slide and can be inserted directly into slide software or viewed in a browser:

1. [Original sequential GUI overview](./diagrams/sequential-gui-overview.svg) — an introductory explanation of the CPU-based desktop workflow, before the MPI material.
2. [Cluster topology](./diagrams/cluster-topology.svg) — supervisor, checkpoint storage, VM/rank roles, restart flow, and remaining single points of failure.
3. [Mixed pipeline dataflow](./diagrams/mixed-pipeline.svg) — parallel base fields, weighted mixing, optional post-processing, collectives, final output, and where full heightmap replicas are required.

```text
                         MPI job (same executable on all ranks)
                      ┌──────────────────────────────────────────┐
                      │                                          │
User options ───────► │ Rank 0: configure and coordinate         │
                      │   ├─ Voronoi: generate and broadcast     │
                      │   │  seeded feature points                │
                      │   ├─ distribute row ownership            │
                      │   ├─ gather / synchronize phases          │
                      │   ├─ optional perturb / erosion            │
                      │   ├─ optional normal calculation           │
                      │   └─ normalize and write PNGs              │
                      │                                          │
                      │ Rank 0 ... Rank P-1: compute own rows    │
                      └──────────────────────────────────────────┘
                                        │
                                        ▼
                              terrain heightmap PNG
                                        │
                                        ▼
                              TerraLite GUI: File > Open
```

## Components and responsibilities

| Component | Responsibility |
|---|---|
| `Core/Parallel/TerrainMPI.cpp` | Headless MPI entry point, argument parsing, configuration broadcasts, balanced row ownership, compute dispatch, result gathering, timing, normalization, and PNG output. |
| `Core/Parallel/CheckpointFile.h` | Versioned checkpoint serialization, configuration validation, checksums, and atomic replacement. |
| `scripts/run_mpi_resilient.sh` | SSH host preflight, rank scaling, bounded MPI retries, and checkpoint resume. |
| `Core/Utils/VoronoiKernel.h` | Shared Voronoi feature generation, per-row ridge calculation, and global heightmap normalization. Used by both the GUI noise code and MPI program. |
| `Core/Utils/PerlinKernel.h` | Shared per-pixel Perlin sampling function and row calculation. The GUI and MPI paths use the same sampling function. |
| `Core/Utils/DiamondSquareKernel.h` | Shared seeded Diamond-square map initialization and row-owned diamond/square phase calculations. The MPI path synchronizes between phases; the GUI uses the same kernel serially. |
| `Core/Utils/MixedHeightKernel.h` | Combines normalized Diamond-square and Voronoi fields for a row range using the configured mix weights. |
| `Core/Utils/PerturbKernel.h` | Row-based bilinear sampling from an immutable, toroidal heightfield using two displacement maps. |
| `Core/Utils/ErosionKernel.h` | Row-based snapshot erosion transfer selection and application of gathered, non-conflicting transfers. |
| `Core/Utils/NormalKernel.h` | Shared central-difference normal calculation for a range of heightfield rows. The GUI uses the full-row path; MPI optionally distributes row ranges and gathers XYZ components. |
| `Core/Utils/Noise.h` | Existing desktop noise operations. Its Voronoi, Perlin, and Diamond-square paths use shared kernels, but the GUI still runs these loops locally and serially. |
| `CMakeLists.txt` | Keeps the GUI and MPI builds optional and separate. `TERRALITE_BUILD_MPI=ON` enables `TerraLiteMPI` and its MPI/GLM dependencies. |
| `tests/NormalKernelTests.cpp` | Checks normal output, perturbation and erosion row partitioning, height conservation, and mixed-height weights. |
| `tests/CheckpointTests.cpp` | Checks checkpoint round-trip, replacement, settings validation, and corruption detection. |
| `README.md` | Ubuntu/WSL build, VM deployment, cluster launch, output download, and GUI import workflow. |

The MPI executable does not create an OpenGL context. This keeps graphics and UI work out of the cluster ranks and lets the output be inspected later in the existing desktop application.

## Runtime sequence

1. When launched through `run_mpi_resilient.sh`, the external supervisor probes hostfile entries over SSH, excludes unreachable hosts, caps ranks to reachable slots, and starts the MPI command. A nonzero MPI exit triggers a bounded restart attempt.
2. `MPI_Init` starts the process group. Each process obtains its rank and the total rank count.
3. Rank 0 parses the options: one base `--algorithm` (`voronoi`, `perlin`, `diamond-square`, or `mixed`), dimensions, algorithm parameters, optional `--perturb` and `--erosion` settings, checkpoint controls, and output paths. It broadcasts the parse result so all ranks either continue or exit consistently.
4. Rank 0 broadcasts the selected algorithm, dimensions, stage parameters, seed, checkpoint settings, and paths to the other ranks.
5. If `--resume` is set, rank 0 reads and validates the checkpoint, then broadcasts its complete heightmap and progress marker. The checkpoint does not persist rank ownership.
6. For Voronoi and mixed modes, rank 0 generates seeded feature-point coordinates and broadcasts them. Perlin values are a deterministic function of pixel coordinates. Diamond-square uses the seed to initialize its corners and derive deterministic per-point perturbations.
7. All ranks derive the same row partition and wait at the pre-compute barrier. Without resume, ranks execute the selected base algorithm as before: independent Voronoi/Perlin rows gather on rank 0; mixed mode computes both fields and mixes row outputs; Diamond-square synchronizes dependent phases with `MPI_Allgatherv`.
8. Once the base heightmap is complete, rank 0 atomically writes a checkpoint if `--checkpoint` was supplied.
9. If `--perturb` is enabled and not already recorded as complete, all ranks generate two seeded Diamond-square displacement maps, sample the immutable source field for owned rows, synchronize the perturbed map, and normalize it. Rank 0 then checkpoints that stage.
10. If `--erosion` is enabled, each iteration reads an immutable height snapshot. Ranks compute one downhill transfer per owned cell, `MPI_Allgatherv` assembles transfer amounts and directions, and ranks compute and synchronize their owned next-height rows. Rank 0 atomically replaces the checkpoint every `--checkpoint-interval` iterations (default 5), and after the last iteration.
11. After final normalization, rank 0 records a pipeline-complete checkpoint. On restart from this stage, terrain generation and post-processing are skipped; final outputs are regenerated.
12. If `--normal-output` was supplied, ranks compute central-difference normals from the final normalized field and `MPI_Gatherv` assembles XYZ floats on rank 0.
13. Rank 0 atomically replaces the grayscale height PNG and optional RGB normal PNG. The PNG outputs can be downloaded from the launch VM; the heightmap can be imported with **File > Open** in TerraLite.

## Work partition and data ownership

For resolution `N` and `P` MPI ranks, rows are distributed contiguously and as evenly as possible:

```text
rowsPerRank(r) = floor(N / P) + (r < N mod P ? 1 : 0)
firstRow(r)    = sum(rowsPerRank(k), k = 0 .. r-1)
```

The first `N mod P` ranks receive one extra row. Rank 0 is both coordinator and a compute rank; there is no separate idle master. Every pixel belongs to exactly one rank, so the compute phase requires no shared writes or locks. If there are more ranks than rows, some ranks receive zero rows.

For Voronoi and Perlin, each rank computes and stores its local height rows, and rank 0 allocates the full height field for the gather and output. Diamond-square, perturbation, and erosion require every rank to store the full field for stencil or sampling reads, but only the owner rank writes each row in a phase. This replicated-map design is straightforward and race-free, but costs more memory and communication.

## Algorithm details

### Voronoi ridges

- Rank 0 uses the requested seed with `std::mt19937_64` to create the feature points, then broadcasts their coordinates.
- Each output pixel independently computes its nearest and second-nearest feature-point distances. Distances wrap at the map edges, producing a periodic/toroidal field.
- The raw ridge value is the nearest squared distance minus the second-nearest squared distance.
- After gathering, rank 0 performs one global normalization. This must happen after all rows arrive so every rank uses the same min/max range.
- The MPI path's seed makes its input reproducible. The desktop Voronoi path currently obtains its seed from `std::random_device`, so its feature-point layout is not controlled by the MPI command-line seed.

### Perlin noise

- Each pixel is sampled at `(x * 0.01, y * 0.01)` using GLM's `glm::perlin`.
- The sample depends only on its coordinates, so ranks can compute separate rows without communication during the compute phase.
- The same per-pixel function is used by the desktop and MPI implementations. Rank 0 still performs global normalization after gathering.
- `--seed`, `--cells`, and `--points-per-cell` do not affect Perlin output.

### Diamond-square

- Rank 0 broadcasts the seed, amplitude, and persistence. Every rank initializes the same four corners using deterministic coordinate-keyed values derived from the seed.
- The algorithm proceeds through repeated **diamond** and **square** phases. Within each phase, each updated point averages four neighbors and applies a seeded perturbation scaled by the current amplitude and the average.
- Each rank updates only points whose rows fall in its balanced row partition. To keep neighbor reads correct across rank boundaries, all ranks maintain a replica of the full map.
- After each diamond phase and each square phase, `MPI_Allgatherv` exchanges each rank's owned rows so every replica has the same inputs for the next phase. These collectives also provide the phase synchronization; the next phase does not start with stale data.
- At the final `step == 1`, same-phase points can be neighbors. The shared kernel reads that phase from a snapshot so results do not depend on rank scheduling or row ownership.
- Amplitude is multiplied by persistence after each pair of phases. The algorithm then follows the same final global normalization and PNG output path as the other modes.
- The shared kernel is also used by the desktop implementation, which selects a fresh random seed per generation. MPI accepts a seed through `--seed`, making its result repeatable. This coordinate-keyed random stream preserves the existing stage formulas but does not reproduce the legacy global random-number sequence; exact GUI-to-MPI comparison is not exposed through the UI.

### Mixed Diamond-square and Voronoi

- `--algorithm mixed` runs both base generators. Diamond-square assigns phase updates by row and synchronizes the full field; Voronoi computes disjoint rows from feature points generated once by rank 0.
- Each component is normalized independently. `MixHeightRows` combines the weighted values for each rank's rows, followed by `MPI_Allgatherv` and final normalization. This mixing happens before optional perturbation and erosion.
- `--diamond-square-mix` defaults to `0.666`; `--voronoi-mix` defaults to `0.333`. These match the GUI's configured weights. A fixed `--seed` makes both MPI patterns reproducible; the GUI still uses random seeds, so identical image output is not expected.

### Perturbation

- `--perturb` generates two deterministic Diamond-square displacement maps with seeds derived from the job seed. Both fields use the configured Diamond-square amplitude and persistence and are normalized before sampling.
- Each rank reads the complete immutable source heightfield and displacement fields, then bilinearly samples its owned output rows. Sampling wraps at the map edges, matching the desktop `HeightMap` behavior.
- `--perturb-displacement` is a fraction of the resolution; the normalized displacement field is scaled using the GUI's default Z scale of `0.5`. After row synchronization, all ranks normalize the resulting heightfield.

### Erosion

- `--erosion` enables a deterministic snapshot-based transfer model, with the GUI's default of 50 iterations. `--erosion-iterations`, `--erosion-talus`, and `--erosion-strength` control iteration count and transfer behavior.
- In each iteration, every source cell reads only the common input snapshot and chooses its lowest diagonal Von Neumann neighbor using the same direction order as the desktop routine. Transfers occur only for positive drops at or below the talus threshold.
- A cell subtracts its outgoing transfer and receives the sum of incoming transfers in fixed direction order. The total height is conserved before final normalization. This simultaneous update avoids the conflicting writes and rank-order dependencies of the desktop's in-place loop, so its output is not expected to match the old serial erosion output byte-for-byte.
- Transfer data and next-height rows are synchronized each iteration. This is straightforward and deterministic but incurs multiple full-map collectives per iteration.

### Image output

The MPI program outputs a single-channel, 8-bit grayscale PNG for the final normalized heightfield, not a mesh or a full terrain project. The default output is `terrain_mpi.png`; use `--output` to choose another path. If `--normal-output` is supplied, it also writes an RGB normal map computed from that final heightfield.

## Communication and performance characteristics

- **Configuration:** a small number of broadcasts distribute the job settings and output path.
- **Voronoi inputs:** feature-point coordinates are broadcast once per job. Perlin has no corresponding input broadcast.
- **Results:** Voronoi and Perlin send their computed float rows to rank 0 with `MPI_Gatherv`. Mixed mode synchronizes Diamond-square phases, replicates Voronoi rows, then synchronizes the mixed rows. Perturbation distributes two Diamond-square maps and synchronizes perturbed rows. Each erosion iteration gathers transfer amounts, directions, and updated height rows. Optional normal generation gathers three floats per vertex to rank 0.
- **Compute complexity:** Perlin, Voronoi mixing, perturbation sampling, each erosion iteration, and normal calculation are proportional to the number of pixels, `O(N^2)`, apart from Diamond-square displacement-map generation. Voronoi generation is proportional to pixels times feature points, `O(N^2 F)`, where `F = cellsPerAxis^2 * pointsPerCell`. Diamond-square performs `O(N^2)` point work across all levels, but synchronizes twice per level, or `O(log N)` full-map exchanges.
- **Central work:** rank 0 normalizes the base field and encodes the complete output images. Post-processing ranks normalize identical replicated fields after synchronization. Gathering and file output can limit scaling as compute is distributed across more ranks.
- **Timing:** “Compute and communication time” covers base height generation. Enabled perturbation and erosion stages report their own compute/communication times; “Normal compute and communication time” covers the final-height broadcast, normal calculation, and gather. All exclude rank 0's PNG encoding and writing.
- **Current parallel model:** MPI distributes rows across processes/VMs. No explicit OpenMP or `std::thread` parallelism is implemented within a rank.

One recorded cluster smoke run generated a 1024 x 1024 Voronoi image with six MPI ranks and reported 0.0363457 seconds for compute and gather. Treat this as a successful-run observation, not a speedup result: a comparable sequential measurement, repeated trials, and end-to-end timing are still required.

The Perlin MPI build has since been confirmed to compile and run successfully on the node cluster. Its generated noise was visually checked and appeared correct. This is an execution and visual-sanity check; it does not establish exact output equivalence across rank counts or a measured speedup.

## Build and deployment shape

- Build `TerraLiteMPI` as a Linux executable in Ubuntu 24.04 (WSL 2 is suitable), with Open MPI installed. The MPI build is headless and can be selected with `TERRALITE_BUILD_GUI=OFF` and `TERRALITE_BUILD_MPI=ON`.
- Copy the same executable to the path expected on every VM and ensure it is executable.
- Launch it with the cluster machinefile. The documented six-rank setup uses the reachable `ens3` interface for Open MPI's TCP data and control traffic; the interface flags matter because the VMs also expose virtual/bridge interfaces.
- Rank 0 writes the PNG in its working directory unless an output path is supplied. Download that file to the local machine to view or import it.

See [README.md](./README.md) for the concrete build, copy, launch, download, and import commands.

## Fault tolerance and recovery boundary

- Checkpoints contain the full heightmap, format version, checksum, stage, erosion iteration, and all computation settings that affect the map. A resume with different terrain settings is rejected; output paths and MPI rank count may change.
- Checkpoints are written by rank 0 to a temporary file in the same directory, flushed, and atomically replaced. Save errors are broadcast so every rank exits consistently. PNGs are also written to temporary files and atomically replaced.
- Checkpoints are taken after base generation, after perturbation when enabled, and periodically during erosion. If a worker or network failure terminates the MPI job, the supervisor probes hosts again, may lower the rank count, and restarts the entire MPI job with `--resume`. The restarted job repartitions rows for its new rank count; it does not replace a failed rank inside the existing communicator.
- The supervisor’s `--max-restarts` is a retry limit after the initial attempt. It retries even when failure occurs before the first checkpoint; in that case, the next attempt starts from the beginning.
- This is job-level restart recovery, not transparent MPI fault tolerance or per-row checkpointing. Work since the most recent checkpoint is repeated.
- The launch VM/controller, its checkpoint filesystem, and the supervisor process are trusted single points of failure. Checkpoint paths must be accessible and persistent on that launch host across attempts. Loss of that host or its storage is not recovered.
- Recovery is implemented but has only been exercised locally with MPI restart/resume and output comparisons. Worker/VM loss recovery and the SSH host-discovery behavior still require validation on the actual multi-node cluster.

## What is and is not parallelized

| Stage or feature | Current status |
|---|---|
| Voronoi height calculation | Distributed by MPI row partitions. |
| Perlin height calculation | Distributed by MPI row partitions. |
| Global normalization and PNG encoding | Base maps are normalized after gathering or row synchronization; mixed and post-processed replicas normalize identically on all ranks. Rank 0 encodes PNGs. |
| GUI/OpenGL work and mesh construction | Remain in the desktop application; not distributed. |
| Diamond-square | Distributed by row ownership with deterministic, seeded values and full-map synchronization after each diamond and square phase. The replicated map is a correctness-first approach with significant communication overhead. |
| Perturbation | Optional distributed stage using seeded Diamond-square displacement maps, immutable full-field reads, and row-owned bilinear sampling. |
| Erosion | Optional deterministic snapshot stage. Ranks gather transfers and compute disjoint next-height rows; this differs from the GUI's ordered in-place update. |
| Normals | Optional distributed stage. Each rank reads the broadcast full normalized height field, computes its owned rows with central differences, and returns XYZ values to rank 0. |
| Mixed base algorithm | Generates Diamond-square and Voronoi in parallel, mixes row outputs with configurable weights, and then allows optional perturbation and erosion. |
| Post-processing pipeline | Optional perturbation then erosion can be applied after any base algorithm, including mixed. The weighted mix defaults match the GUI; fixed MPI seeds make output reproducible. |

## Reliability and current limitations

- This is a static partition: rows are assigned before computation and are not rescheduled dynamically.
- Standard MPI execution remains non-resilient inside a job: a rank exception calls `MPI_Abort`, and a failed VM/rank can terminate the communicator. Recovery is external, using the supervisor and stage checkpoints described above; it restarts the job rather than replacing a rank in place.
- Rank 0 must hold the full result for gathering, normalization, and PNG encoding. Diamond-square additionally stores a full map on every rank and performs two full row exchanges per iteration, which can become a significant memory, communication, and scaling bottleneck.
- Optional normal generation also replicates the full height field on every rank and gathers three floats per vertex on rank 0. A local WSL run with mixed generation, custom weights, perturbation, three erosion iterations, and normal output produced byte-identical height and normal PNGs with one and six ranks. Separately, a user-reported 2048 x 2048 mixed run produced visually plausible height and normal maps; its rank count and post-processing settings were not recorded. These observations do not replace multi-node cluster validation.
- Perturbation and erosion also keep full heightfield replicas. Perturbation runs two distributed Diamond-square fields; erosion exchanges two transfer maps plus the updated heightfield on every iteration, so high iteration counts can be communication-heavy. The new MPI post-processing stages still need cluster validation.
- The initial Diamond-square comparison using one versus six ranks produced different PNGs. After the final-phase snapshot fix, a 1024 x 1024 run with seed `1`, amplitude `0.5`, and persistence `0.666` produced byte-identical one-rank and six-rank PNGs (`cmp exit=0`). A white region was traced to the shared heightmap normalizer dereferencing the minimum-value iterator while mutating the vector; copying the minimum to a scalar fixed it. After rebuilding the cluster executable, the one-rank and six-rank PNGs remained byte-identical and both were visually confirmed correct.
- MPI collective counts are represented as `int`; input validation rejects resolutions whose image element count would exceed the supported count range.
- The distributed executable has no built-in comparison harness or benchmark suite. Validate output equivalence across more resolutions and multi-node rank counts, and collect repeated sequential-versus-MPI measurements before reporting speedup.

## Presentation points

1. **Why rows?** Voronoi and Perlin compute pixels independently; Diamond-square assigns each phase's independent updates by row and synchronizes between dependent phases; perturbation and normals use row-owned outputs; erosion synchronizes snapshot-based transfers and next-height rows.
2. **Why MPI?** It distributes CPU work across separate VM processes and communicates only configuration/feature data and computed row blocks.
3. **What is the coordinator?** Rank 0 also computes rows, then assembles, globally normalizes, and writes the image.
4. **What is the current evidence?** Six ranks successfully generated a 1024 x 1024 Voronoi image, the Perlin MPI path ran on the cluster with a visually plausible result, a local WSL run produced byte-identical mixed height and normal PNGs with one and six ranks while perturbation and erosion were enabled, and a user-reported 2048 x 2048 mixed run looked visually correct. These are correctness checks, not controlled speedup claims.
5. **What remains?** Injected worker/VM failure validation on the real cluster; broader rank-count comparisons for mixed mode and post-processing; communication optimization for Diamond-square and post-processing; and systematic performance comparisons.

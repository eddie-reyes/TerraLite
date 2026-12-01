# TerraLite Parallel Architecture Breakdown

This document describes the parallel implementation on `experimental/parallel` as it exists today. It is intended as a technical reference for the capstone presentation. The MPI program is a headless, distributed heightmap generator with optional distributed normal-map generation; it is not yet a distributed version of the complete interactive terrain application.

## Presentation summary

TerraLite distributes terrain-height calculations across MPI ranks. Rank 0 reads the command-line configuration and coordinates the job; each rank owns a disjoint, contiguous set of image rows. Voronoi and Perlin results are gathered on rank 0; Diamond-square synchronizes the height field after each dependent phase. Rank 0 normalizes the complete field and writes a grayscale PNG. When `--normal-output` is supplied, ranks also compute normal rows from that normalized field and rank 0 writes an RGB normal-map PNG. The current executable supports Voronoi ridges, Perlin noise, and Diamond-square.

```text
                         MPI job (same executable on all ranks)
                      ┌──────────────────────────────────────────┐
                      │                                          │
User options ───────► │ Rank 0: configure and coordinate         │
                      │   ├─ Voronoi: generate and broadcast     │
                      │   │  seeded feature points                │
                      │   ├─ distribute row ownership            │
                      │   ├─ gather / synchronize phases          │
                      │   └─ normalize and write PNG              │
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
| `Core/Utils/VoronoiKernel.h` | Shared Voronoi feature generation, per-row ridge calculation, and global heightmap normalization. Used by both the GUI noise code and MPI program. |
| `Core/Utils/PerlinKernel.h` | Shared per-pixel Perlin sampling function and row calculation. The GUI and MPI paths use the same sampling function. |
| `Core/Utils/DiamondSquareKernel.h` | Shared seeded Diamond-square map initialization and row-owned diamond/square phase calculations. The MPI path synchronizes between phases; the GUI uses the same kernel serially. |
| `Core/Utils/NormalKernel.h` | Shared central-difference normal calculation for a range of heightfield rows. The GUI uses the full-row path; MPI optionally distributes row ranges and gathers XYZ components. |
| `Core/Utils/Noise.h` | Existing desktop noise operations. Its Voronoi, Perlin, and Diamond-square paths use shared kernels, but the GUI still runs these loops locally and serially. |
| `CMakeLists.txt` | Keeps the GUI and MPI builds optional and separate. `TERRALITE_BUILD_MPI=ON` enables `TerraLiteMPI` and its MPI/GLM dependencies. |
| `tests/NormalKernelTests.cpp` | Checks flat and sloped normals, edge sampling, and equality between full-heightfield and partitioned row calculations. |
| `README.md` | Ubuntu/WSL build, VM deployment, cluster launch, output download, and GUI import workflow. |

The MPI executable does not create an OpenGL context. This keeps graphics and UI work out of the cluster ranks and lets the output be inspected later in the existing desktop application.

## Runtime sequence

1. `MPI_Init` starts the process group. Each process obtains its rank and the total rank count.
2. Rank 0 parses the options (`--algorithm` and `--resolution`; Voronoi also uses `--cells`, `--points-per-cell`, and `--seed`; Diamond-square uses `--seed`, `--amplitude`, and `--persistence`; `--normal-output` is optional). It broadcasts the parse result so all ranks either continue or exit consistently.
3. Rank 0 broadcasts the selected algorithm, dimensions, algorithm parameters, seed, and output paths to the other ranks.
4. For Voronoi only, rank 0 generates the seeded feature-point coordinates and broadcasts them. Perlin values are a deterministic function of pixel coordinates. Diamond-square uses the seed to initialize its corners and derive deterministic per-point perturbations.
5. All ranks derive the same row partition and wait at the pre-compute barrier.
6. For Voronoi and Perlin, each rank calculates its assigned rows independently. `MPI_Gatherv` assembles these row blocks on rank 0.
7. For Diamond-square, every rank holds a full copy of the height field for stencil reads. During each diamond or square phase, ranks modify only their owned rows; `MPI_Allgatherv` then synchronizes the updated row ranges to every rank before the next phase.
8. A barrier completes the timed compute-and-communication section.
9. Rank 0 normalizes the complete float heightmap to approximately `[-0.5, 0.5]`, maps it to 8-bit grayscale, and writes the heightmap PNG.
10. If `--normal-output` was supplied, rank 0 broadcasts the normalized height field. Each rank computes central-difference normals for its owned rows, using the center height for neighbors beyond the image edge, then `MPI_Gatherv` assembles XYZ floats on rank 0. Rank 0 maps each component from `[-1, 1]` to `[0, 255]` and writes an RGB PNG.
11. The PNG outputs can be downloaded from the launch VM; the heightmap can be imported with **File > Open** in TerraLite.

## Work partition and data ownership

For resolution `N` and `P` MPI ranks, rows are distributed contiguously and as evenly as possible:

```text
rowsPerRank(r) = floor(N / P) + (r < N mod P ? 1 : 0)
firstRow(r)    = sum(rowsPerRank(k), k = 0 .. r-1)
```

The first `N mod P` ranks receive one extra row. Rank 0 is both coordinator and a compute rank; there is no separate idle master. Every pixel belongs to exactly one rank, so the compute phase requires no shared writes or locks. If there are more ranks than rows, some ranks receive zero rows.

For Voronoi and Perlin, each rank computes and stores its local height rows, and rank 0 allocates the full height field for the gather and output. Diamond-square is different: every rank stores the full height field so it can read neighbors across partition boundaries, but only the owner rank writes each row during a phase. This replicated-map design is straightforward and race-free, but costs more memory and communication.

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

### Image output

The MPI program outputs a single-channel, 8-bit grayscale PNG, not a mesh or a full terrain project. The default output is `terrain_mpi.png`; use `--output` to choose another path. The current grayscale mapping is applied after height normalization.

## Communication and performance characteristics

- **Configuration:** a small number of broadcasts distribute the job settings and output path.
- **Voronoi inputs:** feature-point coordinates are broadcast once per job. Perlin has no corresponding input broadcast.
- **Results:** Voronoi and Perlin send their computed float rows to rank 0 with `MPI_Gatherv`. Diamond-square synchronizes the complete map by exchanging row ranges with `MPI_Allgatherv` after each phase. Optional normal generation broadcasts the normalized full map to every rank and gathers three floats per vertex to rank 0.
- **Compute complexity:** Perlin and normal calculation are proportional to the number of pixels, `O(N^2)`. Voronoi is proportional to pixels times feature points, `O(N^2 F)`, where `F = cellsPerAxis^2 * pointsPerCell`. Diamond-square performs `O(N^2)` point work across all levels, but synchronizes twice per level, or `O(log N)` full-map exchanges.
- **Central work:** rank 0 normalizes and encodes the complete image. Gathering, normalization, and file output can limit scaling as compute is distributed across more ranks.
- **Timing:** “Compute and communication time” covers height generation and its MPI communication/synchronization. When requested, “Normal compute and communication time” separately covers the normalized-height broadcast, distributed normal calculation, and gather. Both exclude rank 0's PNG encoding and writing, so neither is the full end-to-end job time.
- **Current parallel model:** MPI distributes rows across processes/VMs. No explicit OpenMP or `std::thread` parallelism is implemented within a rank.

One recorded cluster smoke run generated a 1024 x 1024 Voronoi image with six MPI ranks and reported 0.0363457 seconds for compute and gather. Treat this as a successful-run observation, not a speedup result: a comparable sequential measurement, repeated trials, and end-to-end timing are still required.

The Perlin MPI build has since been confirmed to compile and run successfully on the node cluster. Its generated noise was visually checked and appeared correct. This is an execution and visual-sanity check; it does not establish exact output equivalence across rank counts or a measured speedup.

## Build and deployment shape

- Build `TerraLiteMPI` as a Linux executable in Ubuntu 24.04 (WSL 2 is suitable), with Open MPI installed. The MPI build is headless and can be selected with `TERRALITE_BUILD_GUI=OFF` and `TERRALITE_BUILD_MPI=ON`.
- Copy the same executable to the path expected on every VM and ensure it is executable.
- Launch it with the cluster machinefile. The documented six-rank setup uses the reachable `ens3` interface for Open MPI's TCP data and control traffic; the interface flags matter because the VMs also expose virtual/bridge interfaces.
- Rank 0 writes the PNG in its working directory unless an output path is supplied. Download that file to the local machine to view or import it.

See [README.md](./README.md) for the concrete build, copy, launch, download, and import commands.

## What is and is not parallelized

| Stage or feature | Current status |
|---|---|
| Voronoi height calculation | Distributed by MPI row partitions. |
| Perlin height calculation | Distributed by MPI row partitions. |
| Global normalization and PNG encoding | Rank 0 only, after gathering. |
| GUI/OpenGL work and mesh construction | Remain in the desktop application; not distributed. |
| Diamond-square | Distributed by row ownership with deterministic, seeded values and full-map synchronization after each diamond and square phase. The replicated map is a correctness-first approach with significant communication overhead. |
| Perturbation | Not part of the MPI executable. Bilinear samples need access to neighboring/source data, and displacement fields need consistent generation. |
| Erosion | Not part of the MPI executable. The current in-place neighbor updates can conflict if naively run in parallel. |
| Normals | Optional distributed stage. Each rank reads the broadcast full normalized height field, computes its owned rows with central differences, and returns XYZ values to rank 0. |
| Full terrain pipeline and noise mixing | Not yet run end-to-end by MPI; the current CLI generates one selected heightmap algorithm at a time. |

## Reliability and current limitations

- This is a static partition: rows are assigned before computation and are not rescheduled dynamically.
- Standard MPI execution is not fault tolerant here. A rank exception calls `MPI_Abort`; a failed VM/rank can terminate the job. There is no checkpointing, retry, or reassignment of unfinished rows.
- Rank 0 must hold the full result for gathering, normalization, and PNG encoding. Diamond-square additionally stores a full map on every rank and performs two full row exchanges per iteration, which can become a significant memory, communication, and scaling bottleneck.
- Optional normal generation also replicates the full height field on every rank and gathers three floats per vertex on rank 0; its correctness is covered by local row-partition tests but the MPI path still needs cluster validation.
- The initial Diamond-square comparison using one versus six ranks produced different PNGs. After the final-phase snapshot fix, a 1024 x 1024 run with seed `1`, amplitude `0.5`, and persistence `0.666` produced byte-identical one-rank and six-rank PNGs (`cmp exit=0`). A white region was traced to the shared heightmap normalizer dereferencing the minimum-value iterator while mutating the vector; copying the minimum to a scalar fixed it. After rebuilding the cluster executable, the one-rank and six-rank PNGs remained byte-identical and both were visually confirmed correct.
- MPI collective counts are represented as `int`; input validation rejects resolutions whose image element count would exceed the supported count range.
- The distributed executable has no built-in comparison harness or benchmark suite. Validate output equivalence across more resolutions and rank counts, and collect repeated sequential-versus-MPI measurements before reporting speedup.

## Presentation points

1. **Why rows?** Voronoi and Perlin compute pixels independently; Diamond-square assigns each phase's independent updates by row and synchronizes between dependent phases; normals use row ownership and shared height samples.
2. **Why MPI?** It distributes CPU work across separate VM processes and communicates only configuration/feature data and computed row blocks.
3. **What is the coordinator?** Rank 0 also computes rows, then assembles, globally normalizes, and writes the image.
4. **What is the current evidence?** Six ranks successfully generated a 1024 x 1024 Voronoi image, and the Perlin MPI path has compiled and run on the cluster with a visually plausible result. Neither observation is a controlled speedup claim.
5. **What remains?** Cluster validation for normal output, communication optimization for Diamond-square and normals, other full-pipeline stages, systematic performance comparisons, and truthful recovery from a worker failure.

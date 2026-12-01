
![Logo](Public/logo.png)

***

**TerraLite** is a terrain generation tool that gives users full agency and control over it's various procedural functions. Written in C++ and OpenGL, TerraLite can generate complex, high-resolution heightmaps in real-time -- all on the CPU.

# References

The terrain generation methods/algorithms in this projects source are based on the ideas presented in:

* "Realtime Procedural Terrain Generation: Realtime Synthesis of Eroded Fractal Terrain for Use in Computer Games" by Jacob Olsen, 2004.   [Link](https://web.mit.edu/cesium/Public/terrain.pdf)

# Features

* Noise Generation
    * Diamond Square (1/f noise)
    * Voronoi diagrams (for feature points)
    * Pertubation displacement
* Erosion simulation
    * Combination of hydraulic and thermal erosion techniques
    * Iterative solver that displaces material from high areas to low areas
    * Samples Von Neumman neighborhoods for efficency
* I/O
    * Export heightmap as .png
    * Import supported heightmaps
 
# Preview
<img src="Public/preview1.png" alt="" width="50%"/><img src="Public/preview2.png" alt="" width="50%"/>

# Build
* Build automation requires Python 3.10+ and Jinja2
  
Project files and build are generated using CMake. I recommend creating a build folder and running 
```
cmake ..
```
from that directory. This will generate relevant project files which you can then use to compile a working executable.

## MPI terrain generation

See [PARALLEL_ARCHITECTURE.md](./PARALLEL_ARCHITECTURE.md) for the implementation breakdown, data flow, parallelization boundaries, and current limitations.

The headless MPI target distributes heightmap calculations across MPI ranks and writes a finalized grayscale PNG. It supports Voronoi ridges, Perlin noise, Diamond-square, and a mixed Diamond-square/Voronoi mode; Voronoi is the default. Optional `--perturb` and `--erosion` flags add distributed post-processing, and `--normal-output` also writes an RGB normal map for the final height field. Build it in Ubuntu 24.04 (WSL 2 is suitable) so the output is a Linux executable:

```
sudo apt update
sudo apt install build-essential cmake openmpi-bin libopenmpi-dev
cd /mnt/c/Users/Eddie/source/repos/TerraLite
cmake -S . -B build-mpi -DTERRALITE_BUILD_GUI=OFF -DTERRALITE_BUILD_MPI=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-mpi --target TerraLiteMPI -j"$(nproc)"

KEY="$HOME/pnd-lab-key.pem"
LAUNCH_VM="HOSTNAME_OR_IP_FROM_MACHINEFILE"
scp -i "$KEY" -o StrictHostKeyChecking=accept-new \
    build-mpi/TerraLiteMPI "ubuntu@$LAUNCH_VM:/home/ubuntu/TerraLite/TerraLiteMPI"
```

Set `LAUNCH_VM` to the first host in the machinefile. Run the following on that launch VM. It assumes the machinefile's first entry is the launch VM and the other nodes use the `ubuntu` account:

```
APP_DIR="$HOME/TerraLite"
KEY="$HOME/pnd-lab-key.pem"
HOSTFILE="$APP_DIR/machinefile"

chmod +x "$APP_DIR/TerraLiteMPI"
for host in $(tail -n +2 "$HOSTFILE" | awk 'NF && $1 !~ /^#/ {print $1}'); do
    scp -i "$KEY" -o StrictHostKeyChecking=accept-new \
        "$APP_DIR/TerraLiteMPI" "ubuntu@$host:$APP_DIR/TerraLiteMPI"
    ssh -i "$KEY" -o StrictHostKeyChecking=accept-new "ubuntu@$host" \
        "chmod +x '$APP_DIR/TerraLiteMPI'"
done

mpirun \
    --mca plm_rsh_agent "ssh -i $KEY -o StrictHostKeyChecking=accept-new" \
    --mca btl_tcp_if_include ens3 \
    --mca oob_tcp_if_include ens3 \
    --hostfile "$HOSTFILE" -np 6 \
    --wdir "$APP_DIR" "$APP_DIR/TerraLiteMPI" \
    --resolution 1024 --seed 1 --output terrain_mpi.png
```

When rebuilding, first copy the newly built `build-mpi/TerraLiteMPI` from WSL to `"$APP_DIR/TerraLiteMPI"` on the launch VM, then rerun the copy loop. The MPI ranks use the `ens3` VM network interface; confirm it is the reachable interface on every node. The key path, username, hostfile location, and number of ranks can be adjusted for the cluster.

Select the base computation with `--algorithm voronoi`, `--algorithm perlin`, `--algorithm diamond-square`, or `--algorithm mixed`. In mixed mode, both seeded Diamond-square and Voronoi fields are computed across ranks, normalized separately, and mixed row-by-row before optional post-processing. The default weights are `0.666` Diamond-square and `0.333` Voronoi, matching the GUI defaults; override them with `--diamond-square-mix N` and `--voronoi-mix N` (each from `0` to `1`, at least one nonzero). For example, change the final application arguments above to `--algorithm perlin --resolution 1024 --output terrain_perlin_mpi.png`, or use `--algorithm mixed --resolution 1024 --seed 1 --amplitude 0.5 --persistence 0.666 --output terrain_mixed_mpi.png`. The `--cells` and `--points-per-cell` options affect Voronoi and mixed modes. Perlin ignores `--seed` unless perturbation is enabled; Voronoi, Diamond-square, and mixed modes use it. Diamond-square defaults to amplitude `0.5` and persistence `0.666`. Mixed mode uses a reproducible seed and normalizes its weighted result for heightmap output, so its image is not expected to match the GUI's random-seed terrain exactly. Rank 0 writes the final heightmap PNG, which can be loaded in TerraLite through **File > Open**.

Both post-processing stages are opt-in and run in order after the selected base algorithm: perturbation, then erosion. `--perturb` creates deterministic displacement fields from the job seed using distributed Diamond-square maps and bilinearly samples the source height field. Its displacement factor defaults to `0.25`; override it with `--perturb-displacement N` (range `0` to `1`). The Diamond-square `--amplitude` and `--persistence` options also shape these displacement fields.

`--erosion` enables 50 iterations by default. Tune it with `--erosion-iterations N` (1 to 100), `--erosion-talus N` (0 to 16, default `4`), and `--erosion-strength N` (0 to 1, default `0.25`). Each iteration computes transfers from a shared height snapshot, then synchronizes the row-owned results. This deterministic, race-free MPI model can differ from the GUI's ordered, in-place erosion output. The talus threshold is scaled by `0.5 / resolution`, matching the GUI's default Z scale. The height field is normalized after each enabled stage.

For example, add `--perturb --erosion --erosion-iterations 50 --normal-output terrain_normal_mpi.png` to a base-algorithm command to generate the processed heightmap and its normal map. Normals are computed from the final normalized height field; rank 0 writes an RGB image with X, Y, and Z mapped from `[-1, 1]` to `[0, 255]`. Use different output filenames when comparing rank counts, then compare the files with `cmp`.

To check Diamond-square output across rank counts, run the same seed and parameters once with `-np 1` and once with `-np 6`, using different `--output` filenames (for example, `diamond_1.png` and `diamond_6.png`). Compare the files on the launch VM with `cmp diamond_1.png diamond_6.png`; they should be identical.

To download the generated PNG to the local Windows Downloads folder, run this from a local PowerShell terminal in the directory containing `pnd-lab-key.pem`:

```
scp -i pnd-lab-key.pem ubuntu@10.166.128.61:~/TerraLite/terrain_mpi.png "$HOME\Downloads\terrain_mpi.png"
```

For a normal map, replace `terrain_mpi.png` in the remote path with the filename supplied to `--normal-output` (for example, `terrain_normal_mpi.png`).

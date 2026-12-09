# Graph generation

In order to track our progress and where we stand against the competition, we generate lots of data and turn it into graphs as seen [here](cmu_performance.md) for CMU, [here](paragon_performance.md) for Paragon, and [here](fight_scene_performance.md) for the Matinee fight scene.

The steps to generate these graphs are detailed here for transparency.

## Generating the compression performance data

The first step is to run the compression algorithms in order to extract the raw performance data. This is done by running the [acl_compressor](https://github.com/nfrechette/acl/tree/develop/tools/acl_compressor) executable.

We run it on the input data with the associated python script found [here](https://github.com/nfrechette/acl/blob/develop/tools/acl_compressor/acl_compressor.py). Typical usage looks like this:

`python acl_compressor.py -acl=<path/to/raw/acl/clips> -stats=<path/to/output/stats> -parallel=4 -csv_summary -csv_bit_rate -csv_error`

This script generates various CSV files.

Yet another script automates dumping various permutations and can be found [here](https://github.com/nfrechette/acl/blob/develop/tools/release_scripts/extract_stats.py).

## Generating the decompression performance data

The [acl_decompressor](https://github.com/nfrechette/acl/tree/develop/tools/acl_decompressor) tool measures the decompression of the clips in `test_data/decomp_data_v8` with Google Benchmark. Each run writes a `benchmark_results.json` file:

*  On desktop platforms, `python make.py -build -bench` builds the tool and `python make.py -run_bench` runs it. The results are in `build/benchmark_results.json`. You can also run the executable directly: `acl_decompressor -metadata=<path/to/metadata.sjson> --benchmark_out=<path/to/benchmark_results.json> --benchmark_out_format=json`.
*  On *iOS*, run the app from *Xcode* or with `xcrun devicectl device process launch`. The app writes `Documents/benchmark_results.json`: copy it from the device with *Xcode* or with `xcrun devicectl device copy from`.
*  On *Android*, `python make.py -compiler android -run_bench` runs the app and `-pull_bench` copies the results from the device.

Keep the console output of each run in an `output.txt` file next to the JSON file. Put each run in its own directory (`run1`, `run2`, `run3`), then put the runs of one platform and one version in a zip file named `decomp-stats-<platform>-<version>.zip` (for example `decomp-stats-ios-arm64-2.2.0.zip`). Put the zip files of the current release and of the previous release in one directory: the graph script reads it.

### Comparing two releases

The delta graphs of the [decompression performance](decompression_performance.md) page show the change from the previous release to the current release. To keep the two releases as comparable as possible, measure both releases on each machine with the same build and the same data:

*  The same compiler, compiler version, and architecture (for example VS 2026, x64 with AVX).
*  The same `acl_decompressor` tool: the tool of the current release, built once with the current library and once with the previous library. Thus only the library changes.
*  The same Google Benchmark library and the same benchmark data (the same `metadata.sjson`).

To build the previous library with the current tool, make a second worktree at the current commit. In it, check out the `includes` directory and the RTM submodule of the previous release (`git checkout <previous tag> -- includes`, then check out the RTM commit of that tag in `external/rtm`). Then change `tools/acl_decompressor/sources/benchmark.cpp` where the API changed between the two releases. Build only the `acl_decompressor` target: the unit tests and the other tools do not compile with the previous headers. Compare the compiler flags of the two builds: they must be the same.

Run the two versions in turn, in the order current, previous, previous, current, current, previous. Thus a slow period of the machine does not change only one version. Keep the 3 runs of each version in its zip file: the graph script uses the smallest median of the runs for each clip, for the absolute graphs and for the change from the previous release.

If a machine cannot measure both releases this way, the page must say which results come from a different tool, compiler, or device.

## Generating the graphs

The generated CSV files in the previous steps can be very large and contain lots of things. In order to make sense of it and to make graph generation easier, we use an array of scripts to parse, extract, and format the data into simpler and cleaner CSV files.

These scripts can be found [here](https://github.com/nfrechette/acl/tree/develop/tools/graph_generation) along with some instructions on how to run them.

The [gen_comp_svg.py](https://github.com/nfrechette/acl/tree/develop/tools/graph_generation/gen_comp_svg.py) script reads the summary and exhaustive error data of one or more releases and writes the SVG graphs of the compression performance pages: `python gen_comp_svg.py --series "<label>" <path> ... -out docs/images -prefix <prefix>`.

The [gen_decomp_svg.py](https://github.com/nfrechette/acl/tree/develop/tools/graph_generation/gen_decomp_svg.py) script reads the directory with the zip files of the decompression results and writes the SVG graphs of the [decompression performance](decompression_performance.md) page: `python gen_decomp_svg.py <path/to/zip/directory> -out docs/images`.

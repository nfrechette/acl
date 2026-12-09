# Graph generation

The scripts found in this folder are used to generate various curated CSV files from the raw input CSV data.

Except for `gen_comp_svg.py` and `gen_decomp_svg.py`, usage takes the form: `python <script.py> <path/to/input_file.sjson>`

The SJSON input file uses a simple and custom format that describes where the raw data lives and other associated information. You can look at the CMU files in this directory for inspiration.

The `extract_stats.py` script found [here](./release_scripts/extract_stats.py) is used to generate the raw data necessary for most scripts.

## gen_bit_rate_stats.py

This script aggregates the raw data and formats the bit rate usage frequency.

## gen_comp_svg.py

This script reads the compression summary and exhaustive error data of one or more releases and writes the SVG graphs of the compression performance pages. It uses only the Python standard library.

Usage: `python gen_comp_svg.py --series <label> <path> [<path> ...] [-out <output dir>] [-prefix <file name prefix>] [-title <dataset name>]`

Each `--series` argument takes a label and one or more input paths. An input path can be a CSV file (`stats_summary.csv`, `stats_error.csv`, `full_errors.csv`, or `full_errors_top10.csv`), a directory that holds those files, a `.zip` archive, or a `.7z` archive (streamed with `bsdtar` or `7z`).

For datasets with more than 20 clips, the script writes:

*  `<prefix>_compression_ratio_vs_max_error.svg`: scatter plot of compression ratio against max error per clip
*  `<prefix>_compression_ratio_distribution.svg`: sorted compression ratio across clip percentiles
*  `<prefix>_max_error_distribution.svg`: sorted max error across clip percentiles
*  `<prefix>_exhaustive_error.svg`: exhaustive error percentiles from 0% to 100%
*  `<prefix>_exhaustive_error_top_10.svg`: exhaustive error percentiles from 90% to 100%
*  `<prefix>_clip_durations.svg`: sorted clip durations across clip percentiles

For datasets with 20 clips or fewer, the script writes:

*  `<prefix>_compression_ratio.svg`: per-clip compression ratio comparison
*  `<prefix>_max_error.svg`: per-clip max error comparison
*  `<prefix>_exhaustive_error.svg`: exhaustive error percentiles from 0% to 100%
*  `<prefix>_exhaustive_error_top_10.svg`: exhaustive error percentiles from 90% to 100%

## gen_decomp_svg.py

This script reads the decompression results of each platform and writes the SVG graphs of the [decompression performance](../../docs/decompression_performance.md) page. It does not need a plotting package.

Usage: `python gen_decomp_svg.py <path/to/zip/directory> [-out <output dir>] [-prefix <file name prefix>]`

The directory holds one zip file for each platform and version: `decomp-stats-<platform>-<version>.zip`, for example `decomp-stats-ios-arm64-2.2.0.zip`. The script ignores the other files. Each directory in a zip file that holds a `benchmark_results.json` file is one run, and the script uses the smallest median of the runs for each clip. The highest version is the current release, and the next lower version is the baseline of the delta graphs. The `PLATFORM_LABELS` table in the script gives the label and the order of the rows of each platform. See [Comparing two releases](../../docs/graph_generation.md#comparing-two-releases) for how to measure the two releases on each machine.

The script writes:

*  `acl_decomp_{pose,bone}_regression.svg`: one row per platform and one dot per regression clip
*  `acl_decomp_{pose,bone}_matinee.svg`: the time of each Matinee fight scene clip on each platform, with a log scale
*  `acl_decomp_delta_{pose,bone}.svg`: the change of the time of each clip from the baseline version. The script writes these graphs only when the input file has a `baseline_version`. They show each platform that has results for both versions

## gen_full_error_stats.py

This script reads the very large raw data files and outputs the percentiles. This reduces the amount of data so that we can actually see how it looks without manipulating millions of rows.

Note: This scripts uses a *LOT* of memory. It is preferable to run it with 64-bit python to avoid running out of memory.

## gen_summary_stats.py

This script takes in the summary input data and converts it into various output CSV files that track the metrics we care about: clip durations, compression ratio, compression ratio by the raw size, max error, max error by raw size, and the compression ratio by max error.

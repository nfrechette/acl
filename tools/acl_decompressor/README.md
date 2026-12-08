# acl_decompressor in a nutshell

This tool serves two purposes:

*  Approximate a real game engine integration in order to reliably measure decompression performance
*  Extract decompression statistics

## Decompression statistics

The tool runs with Google Benchmark and writes its results to a JSON file. See [Generating the decompression performance data](../../docs/graph_generation.md#generating-the-decompression-performance-data) for how to run it on each platform and how to make the graphs of a release.

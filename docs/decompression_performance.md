# Decompression performance

In order to measure the decompression performance, the [acl_decompressor](https://github.com/nfrechette/acl/tree/develop/tools/acl_decompressor) tool is used to extract the relevant metrics and a [python script](https://github.com/nfrechette/acl/tree/develop/tools/graph_generation) is used to parse them.

Here are the clips we measure on:

*  The 42 [regression clips](https://github.com/nfrechette/acl/tree/develop/test_data) from [CMU](cmu_performance.md) database
*  The 5 clips from the [Matinee fight](fight_scene_performance.md) scene

Note that the data is not yet conveniently packaged.

Here are the platforms we measure on:

*  Desktop: Ryzen 2950X @ 3.5 GHz (x64 with AVX2 at the x86-64-v3 level, VS 2026)
*  Laptop: MacBook Pro M1 Max @ 3.2 GHz (for v2.2 and later)
*  Phone: Android Pixel 3 @ 2.5 GHz (for v2.0 and earlier)
*  Phone: Android Pixel 9 @ 3.1 GHz (for v2.2 and later)
*  Tablet: iPad Pro 10.5 inch @ 2.39 GHz

We only show a few compilers and architectures to keep the graphs readable.

**Unless otherwise specified, the results are from release [2.2.0](https://github.com/nfrechette/acl/releases/tag/v2.2.0)**

The [gen_decomp_svg.py](https://github.com/nfrechette/acl/tree/develop/tools/graph_generation/gen_decomp_svg.py) script makes the graphs from the results of the `acl_decompressor` tool. Each value in the graphs is the smallest median of 3 runs.

## Uniformly sampled algorithm

The uniformly sampled algorithm offers consistent performance regardless of the playback direction. Shown here is the median performance of `decompress_pose` with a cold CPU cache for **3** clips with forward, backward, and random playback on the *iPad*. Each value is the smallest median of 3 runs.

| Clip Name    | Forward   | Backward  | Random    |
| ------------ | --------- | --------- | --------- |
| 104_30       | 0.670 us  | 0.718 us  | 0.718 us  |
| Trooper_1    | 2.049 us  | 2.239 us  | 2.207 us  |
| Trooper_Main | 22.123 us | 22.153 us | 22.161 us |

As can be seen, the performance is consistent regardless of the playback direction. It also remains consistent regardless of the clip sample rate and the clip playback rate.

### decompress_pose

This function decompresses a whole pose in one go. Shown here is forward playback with a cold CPU cache.

![decompress_pose in the regression clips](images/acl_decomp_pose_regression.svg)

![decompress_pose in the Matinee fight scene](images/acl_decomp_pose_matinee.svg)

Here is the change from 2.1 to 2.2. On each platform, the 2.2 `acl_decompressor` tool measured both versions with the same compiler: the change comes only from the library (see [how to compare two releases](graph_generation.md#comparing-two-releases)).

![decompress_pose speed change from 2.1 to 2.2](images/acl_decomp_delta_pose.svg)

### decompress_bone

This function decompresses a single bone. To generate the graphs, we measure the cost of decompressing a whole pose one bone at a time. Shown here is forward playback with a cold CPU cache.

![decompress_bone in the regression clips](images/acl_decomp_bone_regression.svg)

![decompress_bone in the Matinee fight scene](images/acl_decomp_bone_matinee.svg)

Here is the change from 2.1 to 2.2, measured in the same way as for `decompress_pose`:

![decompress_bone speed change from 2.1 to 2.2](images/acl_decomp_delta_bone.svg)

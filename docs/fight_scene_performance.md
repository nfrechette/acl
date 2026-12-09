# Matinee fight scene performance

|                       | v2.2.0 | v2.1.0 | v2.0.0 |
| --------------------- | --------- | --------- | --------- |
| **Compressed size**   | 7.77 MB | 8.06 MB | 8.18 MB |
| **Compression ratio** | 8.03 : 1 | 7.74 : 1 | 7.62 : 1 |
| **Compression time**  | 10.45s | 5.27s | 3.86s |
| **Compression speed**  | 6114.78 KB/sec | 12125.77 KB/sec | 16534.75 KB/sec |
| **Max error**         | 0.0100 cm | 0.0235 cm | 0.0635 cm |
| **Error 99<sup>th</sup> percentile** | 0.0095 cm | 0.0094 cm | 0.0201 cm |
| **Samples below error threshold** | 100.00 % | 99.94 % | 97.91 % |

# Data and method used

To compile these statistics, the [Matinee fight scene](https://nfrechette.github.io/2017/10/05/acl_in_ue4/) is used.

*  Number of clips: **5**
*  Sample rate: **30 FPS**
*  Cinematic duration: **66 seconds**
*  *Troopers* 1-4 have **71** bones and the *Main Trooper* has **551** bones
*  Raw size: **62.38 MB** (10x float32 * num bones * num samples)

ACL supports various compression methods but only the overall best variant will be tracked here (see `get_default_compression_settings()` for details).

The error is measured **3cm** away from each bone to simulate the visual mesh skinning process as described [here](error_metrics.md) with the default error threshold of **0.01cm**. The **99th** percentile and the number of samples below the error threshold are calculated by measuring the error on every bone at every sample.

The performance of ACL in Unreal Engine is tracked by the plugin [here](https://github.com/nfrechette/acl-ue4-plugin/blob/develop/Docs/fight_scene_performance.md).

# Results in images

![Compression ratio per clip](images/acl_matinee_compression_ratio.svg)

![Max error per clip](images/acl_matinee_max_error.svg)

![Distribution of the error for every bone at every keyframe](images/acl_matinee_exhaustive_error.svg)

![Distribution of the error for every bone at every keyframe (top 10%)](images/acl_matinee_exhaustive_error_top_10.svg)

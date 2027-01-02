# Migrating from older releases

## Migrating to ACL 2.3 from 2.2

### Double precision for sample time, duration, and sample rate

ACL 2.3 uses `double` for sample time, duration, and sample rate in the public API:

*  `calculate_num_samples`, `calculate_duration`, and `calculate_finite_duration`
*  `find_linear_interpolation_samples_with_duration` and `find_linear_interpolation_samples_with_sample_rate` (`out_interpolation_alpha` stays `float`)
*  `find_linear_interpolation_alpha` (the 5-argument `float` overload is deprecated for removal in v2.4; integer `sample_index` arguments are ambiguous while both overloads exist)
*  `compressed_tracks::get_sample_rate()`, `get_duration()`, and `get_finite_duration()`
*  `decompression_context::seek(double sample_time, sample_rounding_policy)`
*  `track::get_sample_rate()` and the `track_typed::make_*` factories
*  `track_array::get_sample_rate()`, `get_duration()`, `get_finite_duration()`, `sample_tracks()`, and `sample_track()`
*  `track_error::sample_time`

Callers that use constant samples or exact frame times must also compute and clamp `sample_time` in `double`. A `float` sample time promoted to `double` keeps its `float` rounding error.

When `float(alpha) == 1.0F`, `find_linear_interpolation_samples_*` advances `sample_index0` before it applies the rounding policy. For `sample_looping_policy::wrap`, it wraps to sample `0`. For `sample_looping_policy::clamp`, it clamps to the last sample.

`compress_track_list` rejects tracks with `UINT32_MAX` samples so `sample_index0` cannot overflow.

### Compressed data format

The compressed data version is now `v02_03_99_0`. `tracks_header` stays at 24 bytes:

*  `sample_rate` is a 48-bit rational (`uint32_t` numerator and `uint16_t` denominator). Denominator `0` indicates that the numerator holds an IEEE 754 `float`.
*  The `v02_03_99_0` header omits `algorithm_type8` (`compressed_tracks::get_algorithm_type()` returns `algorithm_type8::uniformly_sampled`).
*  `track_type8` moves into `misc_packed` bits `[21, 29)`.
*  Each segment range component uses the 9/7 scaled squared format (2 bytes per component).
*  Transform sub-track types pack from LSB to MSB.
*  Animated sample bit streams for transform and scalar tracks pack in little-endian bit order.
*  Drop-component constant rotations pack in 8-wide SoA groups (`quatf_full` stays AoS).

ACL 2.3 continues to decompress `v02_00_00` through `v02_02_00` clips without conversion.

### Bit-copy and variable bit-packing helpers

The bit-copy helper in `acl/core/memory_utils.h` and the variable bit-packing helpers in `acl/math/scalar_packing.h` and `acl/math/vector4_packing.h` now have explicit `_be` (big-endian) and `_le` (little-endian) variants:

*  `memcpy_bits_be` and `memcpy_bits_le`
*  `unpack_scalarf_32_unsafe_be` / `_le` and `unpack_scalarf_uXX_unsafe_be` / `_le`
*  `unpack_vector4_128_unsafe_be` / `_le`, `unpack_vector3_96_unsafe_be` / `_le` (two-argument bit-offset overload), and `unpack_vector2_64_unsafe_be` / `_le`
*  `pack_vector4_uXX_unsafe_be` / `_le`, `unpack_vector4_uXX_unsafe_be` / `_le`, `pack_vector3_uXX_unsafe_be` / `_le`, `pack_vector3_sXX_unsafe_be` / `_le`, `unpack_vector3_uXX_unsafe_be` / `_le`, `unpack_vector3_sXX_unsafe_be` / `_le`, `pack_vector2_uXX_unsafe_be` / `_le`, and `unpack_vector2_uXX_unsafe_be` / `_le`

The unsuffixed big-endian helpers are deprecated and will be removed in v2.4. Update callers to use the `_be` or `_le` variant.

## Migrating to ACL 2.2 from 2.1

### Dependencies

ACL 2.2 needs [Realtime Math](https://github.com/nfrechette/rtm) 2.4.0 or later, because it uses the `vqv` names of RTM. ACL 2.1 used RTM 2.2. ACL 2.2 uses the same version of [sjson-cpp](https://github.com/nfrechette/sjson-cpp) as ACL 2.1 (0.9.0).

### The qvv names are now vqv

RTM 2.4 renames `qvv` to `vqv`, because the new name follows the order of the operations. ACL 2.2 uses the same names. The old names are deprecated, and ACL 2.3 will remove them:

| ACL 2.1 | ACL 2.2 |
| ------- | ------- |
| `track_qvvf` | `track_vqvf` |
| `track_array_qvvf` | `track_array_vqvf` |
| `track_type8::qvvf` | `track_type8::vqvf` |
| `qvvf_transform_error_metric` | `vqvf_transform_error_metric` |
| `qvvf_precise_transform_error_metric` | `vqvf_precise_transform_error_metric` |
| `qvvf_matrix3x4f_transform_error_metric` | `vqvf_matrix3x4f_transform_error_metric` |
| `additive_qvvf_transform_error_metric` | `additive_vqvf_transform_error_metric` |
| `acl/math/qvvf.h` | `acl/math/vqvf.h` |

The compiler gives no deprecation warning for `track_type8::qvvf`, because C++11 and C++14 do not support the attribute on an enum value. The clip reader reads the `qvvf` and the `vqvf` track types, and the clip writer writes `vqvf`.

### Scalar tracks

The new `compression_settings::scalar_format` setting selects the format of the scalar tracks. Its default value is `scalar_format8::scalarf_full`, the same as the default formats of the transform tracks. In ACL 2.1, scalar tracks always used a variable bit rate.

Thus, when you construct a `compression_settings` yourself, ACL 2.2 keeps your scalar tracks with full precision, and the compressed data is larger. To keep the variable bit rate, use `get_default_compression_settings()`, or set `scalar_format` to `scalar_format8::scalarf_variable`.

### Error metrics

`compression_settings::error_metric` and `pre_process_settings_t::error_metric` are deprecated. ACL 2.3 will remove them. The compiler gives a deprecation warning when your code uses them. To disable all ACL deprecation warnings, define `ACL_NO_DEPRECATION`. Use these settings instead:

*  `transform_runtime_type`: the transform type that your runtime uses to compose transforms. The default, `automatic`, uses VQM arithmetic with scale.
*  `custom_transform_adapter`: your own transform type, with `transform_runtime_type_t::custom`.
*  `transform_metric`: the measurement of the error. When it is `nullptr`, compression uses the default metric of the runtime transform type.

With these settings, compression applies the additive base itself, and it always uses the faster bit rate algorithm. See [error metrics](error_metrics.md) for the runtime transform type of each legacy error metric.

To measure the error as compression does, use the `calculate_compression_error` overloads that take the compression settings. The overloads that take an `itransform_error_metric` are deprecated.

`itransform_error_metric` and the legacy error metrics (`vqvf_transform_error_metric` and the others) are also deprecated. To measure the error with your own transform type, implement an `itransform_adapter`. To measure it in your own way, implement an `itransform_metric`.

### Rotation formats

The default rotation format is now `quatf_drop_largest_variable` (see [rotation formats](rotation_and_vector_formats.md#dropping-the-largest-quaternion-component)), and `default_transform_decompression_settings` supports only this rotation format. If you decompress clips that use `quatf_drop_w_variable`, for example clips compressed with ACL 2.1 or with your own compression settings, override `is_rotation_format_supported` in your decompression settings:

```c++
struct my_decompression_settings : public default_transform_decompression_settings
{
	static constexpr bool is_rotation_format_supported(rotation_format8 format)
	{
		return format == rotation_format8::quatf_drop_largest_variable || format == rotation_format8::quatf_drop_w_variable;
	}
};
```

### Return values

Each public function that returns a value now has the `ACL_NO_DISCARD` macro. With C++17 and later, it is `[[nodiscard]]`: the compiler gives a warning when your code does not use the return value, for example the `bool` of `decompression_context::initialize` or the `error_result` of `pre_process_track_list`. Check the return value. To keep the previous behavior, define `ACL_NO_DISCARD` as empty before you include ACL (see [configuration macros](configuration_macros.md)).

### Additive clips and the transform space

A `transform_base_desc_t` now holds the base of an additive clip and its additive format, and the track array holds its transform space (see [here](additive_clips.md#the-transform-space)). These APIs are deprecated, and ACL 2.3 will remove them:

*  The `compress_track_list` overload that takes `additive_base_track_list` and `additive_format`. Use the overload that takes a `transform_base_desc_t`. The old overload ignores an empty base. The new overload returns an error when the base format is not `none` and the base is null or empty.
*  `pre_process_settings_t::additive_base` and `pre_process_settings_t::additive_format`. Use `pre_process_settings_t::transform_base`. Pre-processing returns an error when you set both.

To combine a clip with its base in your own way, you overrode `itransform_error_metric::apply_additive_to_base`. Now, implement an `itransform_base_adapter_t` and use the `custom` base format (see [here](additive_clips.md#custom-base-format)). Your adapter then works with each runtime transform type and each transform metric.

If you keep your own legacy error metric until you migrate, the order of the calls changed. Compression now applies the additive base before it calls `convert_transforms`. Thus `apply_additive_to_base` always receives `rtm::vqvf` transforms, also when your metric converts the transforms to another type.

To measure the error of an additive clip as compression does, use the `calculate_compression_error` overload that takes the compression settings and a `transform_base_desc_t`.

The functions that take a legacy error metric (`itransform_error_metric`) support only transform tracks in local space. They return an invalid error for another transform space.

`additive1` (`transform_add1`, `convert_to_additive1`, and `apply_additive_to_base_no_scale`) now multiplies the rotations as `rtm::quat_mul(base.rotation, additive.rotation)` so it matches Unreal Engine. In ACL 2.1, it used `rtm::quat_mul(additive.rotation, base.rotation)`. `transform_add_no_scale` is deprecated because `additive0` and `additive1` no longer share the same rotation order: use `transform_add0_no_scale` or `transform_add1_no_scale`. ACL 2.3 will remove `transform_add_no_scale`.

```c++
// ACL 2.1
compress_track_list(allocator, tracks, settings, base_tracks, additive_clip_format8::additive1, out_compressed_tracks, stats);

// ACL 2.2
transform_base_desc_t transform_base;
transform_base.format = additive_clip_format8::additive1;
transform_base.tracks = &base_tracks;
compress_track_list(allocator, tracks, settings, transform_base, out_compressed_tracks, stats);
```

### New transform track types

`track_type8` has two new values: `vqf` (rotation and translation) and `vqsf` (rotation, translation, and uniform scale). If your code has a `switch` on `track_type8`, add these values or a `default` case. Otherwise, the compiler can give a warning.

### Compressed data

ACL 2.2 writes the compressed data with the format version `v02_02_00`. ACL 2.2 decompresses the data of ACL 2.0 and 2.1, but ACL 2.1 cannot decompress the data of ACL 2.2.

With the same clip and the same settings, the compressed data of ACL 2.2 can be different from ACL 2.1, with a slightly different size and error. For example:

*  The `recommended` pre-process actions now include `sanitize_identity_rotations`. With the lossy policy, it can change the rotations.
*  Compression no longer normalizes a transform after it combines the transform with the additive base. The error that compression measures is now the same as the error that `calculate_compression_error` measures.

## Migrating to ACL 2.0 from 1.3

ACL 2.0 brought along with it a lot of cleanup of high level APIs, file organization, and migrated all math usage to [Realtime Math](https://github.com/nfrechette/rtm).

### Coding standard

Most code in ACL 1.3 used `CamelCase` but everything has now been migrated to `snake_case`. This is to ensure consistency with the rest of the C++ standard library and other prominant libraries. Enums, classes, and functions have been renamed to the new standard but have otherwise mostly kept the same names.

### Code organization

All implementation details have now been moved into the `acl::acl_impl` namespace to avoid polluting the main namespace. Most of that code now also lives under `impl` directories (e.g. `acl/compression/impl/clip_context.h`).

Furthermore, the public headers try and stay as lean as possible with only function and type signatures where possible. Implementation details have been moved to headers with a `.impl.h` suffix (e.g. `acl/compression/impl/compress.impl.h`).

Going forward, only code in public headers will be subject to deprecation rules and backward compatibility support. Implementation details are free to move and change in any release.

### Realtime Math

RTM started off as a fork of ACL that contained only its math and it is maintained separately. Types were renamed but most functions have kept the same name.

* acl::Vector4_32 -> rtm::vector4f
* acl::Quat_32 -> rtm::quatf
* acl::Transform_32 -> rtm::qvvf

See the ACL source code for example usage but migrating should be mostly painless.

ACL now relies on RTM to detect the compiler used and the architecture being compiled to. It also relies on RTM for a few other math and code generation related macros. All macros start with a `RTM_` prefix much like previously `ACL_`. Macros mostly kept the same name with the new prefix.

### New compression and decompression APIs

ACL 1.3 introduced a new compression/decompression APIs for scalar tracks that used `acl::track_array` and `acl::track`. Both of these have typed aliases as well for the supported math types (e.g. `acl::track_qvvf`). ACL 2.0 now exclusively uses this new API even for hierarchical joint based animations. See [here](compressing_raw_tracks.md) for example compression usage.

The same feature set is still supported but some parameters moved out of the `acl::CompressionSettings` (now called `acl::compression_settings`) and have been made tunable per individual track.

A single header now contains all compression related entry points under [acl/compression/compress.h](https://github.com/nfrechette/acl/blob/develop/includes/acl/compression/compress.h).

The decompression API is very similar to the old one and migrating should be fairly straight forward. It relies on as much statically known information as possible via `acl::decompression_settings` to strip out as much unused code as possible. Backwards compatibility with older file formats is also controlled that way. A few other features are controlled that way as well. See [here](decompressing_a_track_list.md) for example decompression usage.

A single header now contains all decompression related entry points under [acl/decompression/decompress.h](https://github.com/nfrechette/acl/blob/develop/includes/acl/decompression/decompress.h).

### Error metrics

While the logic of the error metric hasn't itself changed, the API has been rewritten in order to allow better code generation and faster execution. The old `ISkeletalErrorMetric` interface has been renamed to `itransform_error_metric` and it can be found under [acl/compression/transform_error_metrics.h](https://github.com/nfrechette/acl/blob/develop/includes/acl/compression/transform_error_metrics.h).

Error metrics now allow operating and caching other transform types (e.g. `rtm::matrix3x4f`). See the above header for example usage.

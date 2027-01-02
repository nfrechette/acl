////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2026 Nicholas Frechette & Animation Compression Library contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
////////////////////////////////////////////////////////////////////////////////

#include "catch2.impl.h"

#include <acl/compression/compress.h>
#include <acl/compression/convert.h>
#include <acl/compression/track_array.h>
#include <acl/core/ansi_allocator.h>
#include <acl/core/compressed_database.h>
#include <acl/core/compressed_tracks.h>
#include <acl/core/compressed_tracks_version.h>
#include <acl/core/hash.h>
#include <acl/core/memory_utils.h>
#include <acl/core/impl/compressed_headers.h>
#include <acl/core/impl/debug_track_writer.h>
#include <acl/core/impl/segment_range_packing.h>
#include <acl/core/impl/variable_bit_rates.h>
#include <acl/decompression/decompress.h>
#include <acl/decompression/database/database.h>

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>
#include <rtm/vqf.h>
#include <rtm/vqsf.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

using namespace acl;
using namespace acl::acl_impl;

namespace
{
	struct all_transform_settings_any_t : public debug_transform_decompression_settings
	{
		using database_settings_type = debug_database_settings;
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::any; }
	};

	struct all_transform_settings_v23_t : public debug_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_03_99_0; }
	};

	struct all_transform_settings_v22_t : public debug_transform_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_02_00; }
	};

	struct all_scalar_settings_v23_t : public default_scalar_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_03_99_0; }
	};

	struct all_scalar_settings_v22_t : public default_scalar_decompression_settings
	{
		static constexpr compressed_tracks_version16 version_supported() { return compressed_tracks_version16::v02_02_00; }
	};

	void copy_field_le_to_be(uint8_t* dst, const uint8_t* src, uint64_t bit_offset, uint32_t num_bits)
	{
		uint32_t value = 0U;
		memcpy_bits_le(&value, 0U, src, bit_offset, num_bits);
		uint32_t value_be = byte_swap(value << (32U - num_bits));
		memcpy_bits_be(dst, bit_offset, &value_be, 0U, num_bits);
	}

	// Converts any v02_03_99_0 transform clip (variable or full precision, single or multi-segment) to v02_02_00 in-place.
	void convert_transform_clip_v23_to_v22(compressed_tracks* tracks)
	{
		uint8_t* raw_bytes = reinterpret_cast<uint8_t*>(tracks);
		tracks_header_v2_t v2_header = {};
		std::memcpy(&v2_header, raw_bytes + sizeof(raw_buffer_header), sizeof(v2_header));

		const track_type8 track_type = v2_header.get_track_type();
		const uint32_t num_tracks = v2_header.num_tracks;
		const bool is_uniform_scale = track_type == track_type8::vqsf;
		const rotation_format8 rot_format = v2_header.get_rotation_format();
		const vector_format8 trans_format = v2_header.get_translation_format();
		const vector_format8 scale_format = v2_header.get_scale_format();
		const bool is_rot_var = is_rotation_format_variable(rot_format);
		const bool is_trans_var = is_vector_format_variable(trans_format);
		const bool is_scale_var = is_vector_format_variable(scale_format);

		transform_tracks_header& transform_header = get_transform_tracks_header(*tracks);
		const uint32_t num_rot = transform_header.num_animated_rotation_sub_tracks;
		const uint32_t num_rot_padded = align_to(num_rot, 4U);
		const uint32_t num_trans = transform_header.num_animated_translation_sub_tracks;
		const uint32_t num_scale = transform_header.num_animated_scale_sub_tracks;
		const uint32_t num_rot_full_components = (rot_format == rotation_format8::quatf_full) ? 4U : 3U;
		const uint32_t num_scale_components = is_uniform_scale ? 1U : 3U;

		segment_header* segment_headers = transform_header.get_segment_headers();
		for (uint32_t seg_index = 0U; seg_index < transform_header.num_segments; ++seg_index)
		{
			uint8_t* format_per_track_data = nullptr;
			uint8_t* range_data = nullptr;
			uint8_t* animated_data = nullptr;
			transform_header.get_segment_data(v2_header, segment_headers[seg_index], format_per_track_data, range_data, animated_data);

			// Convert 9/7 segment ranges to 8/8 linear when there are multiple segments
			if (transform_header.has_multiple_segments())
			{
				uint8_t* fmt_ptr = format_per_track_data;
				uint8_t* range_ptr = range_data;

				if (is_rot_var)
				{
					const uint32_t num_rot_groups = num_rot_padded / 4U;
					for (uint32_t group_index = 0U; group_index < num_rot_groups; ++group_index)
					{
						for (uint32_t lane = 0U; lane < 4U; ++lane)
						{
							if ((fmt_ptr[lane] & 0x1FU) == 0U)
								continue;

							for (uint32_t comp = 0U; comp < 3U; ++comp)
							{
								const uint32_t lo_offset = comp * 4U + lane;
								const uint32_t hi_offset = (comp + 3U) * 4U + lane;
								const uint16_t packed = uint16_t(uint32_t(range_ptr[lo_offset]) | (uint32_t(range_ptr[hi_offset]) << 8U));
								float min_flt;
								float ext_flt;
								unpack_segment_range_scalar_9_7(packed, min_flt, ext_flt);
								range_ptr[lo_offset] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(min_flt * 255.0F + 0.5F), 0.0F, 255.0F));
								range_ptr[hi_offset] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(ext_flt * 255.0F + 0.5F), 0.0F, 255.0F));
							}
						}
						fmt_ptr += 4U;
						range_ptr += 24U;
					}
				}

				if (is_trans_var)
				{
					for (uint32_t i = 0U; i < num_trans; ++i)
					{
						if (fmt_ptr[i] != 0U)
						{
							uint8_t min_u8[3];
							uint8_t ext_u8[3];
							for (uint32_t comp = 0U; comp < 3U; ++comp)
							{
								const uint16_t packed = unaligned_load<uint16_t>(range_ptr + comp * 2U);
								float min_flt;
								float ext_flt;
								unpack_segment_range_scalar_9_7(packed, min_flt, ext_flt);
								min_u8[comp] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(min_flt * 255.0F + 0.5F), 0.0F, 255.0F));
								ext_u8[comp] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(ext_flt * 255.0F + 0.5F), 0.0F, 255.0F));
							}
							std::memcpy(range_ptr + 0U, min_u8, 3U);
							std::memcpy(range_ptr + 3U, ext_u8, 3U);
						}
						range_ptr += 6U;
					}
					fmt_ptr += num_trans;
				}

				if (is_scale_var)
				{
					for (uint32_t i = 0U; i < num_scale; ++i)
					{
						if (is_uniform_scale)
						{
							if (fmt_ptr[i] != 0U)
							{
								const uint16_t packed = unaligned_load<uint16_t>(range_ptr);
								float min_flt;
								float ext_flt;
								unpack_segment_range_scalar_9_7(packed, min_flt, ext_flt);
								range_ptr[0] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(min_flt * 255.0F + 0.5F), 0.0F, 255.0F));
								range_ptr[1] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(ext_flt * 255.0F + 0.5F), 0.0F, 255.0F));
							}
							range_ptr += 2U;
						}
						else
						{
							if (fmt_ptr[i] != 0U)
							{
								uint8_t min_u8[3];
								uint8_t ext_u8[3];
								for (uint32_t comp = 0U; comp < 3U; ++comp)
								{
									const uint16_t packed = unaligned_load<uint16_t>(range_ptr + comp * 2U);
									float min_flt;
									float ext_flt;
									unpack_segment_range_scalar_9_7(packed, min_flt, ext_flt);
									min_u8[comp] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(min_flt * 255.0F + 0.5F), 0.0F, 255.0F));
									ext_u8[comp] = uint8_t(rtm::scalar_clamp(rtm::scalar_floor(ext_flt * 255.0F + 0.5F), 0.0F, 255.0F));
								}
								std::memcpy(range_ptr + 0U, min_u8, 3U);
								std::memcpy(range_ptr + 3U, ext_u8, 3U);
							}
							range_ptr += 6U;
						}
					}
				}
			}

			// Convert animated samples from LE to BE
			uint32_t seg_num_samples = v2_header.num_samples;
			if (transform_header.has_multiple_segments())
			{
				const uint32_t* seg_start_indices = transform_header.get_segment_start_indices();
				seg_num_samples = (seg_index + 1U < transform_header.num_segments)
					? (seg_start_indices[seg_index + 1U] - seg_start_indices[seg_index])
					: (v2_header.num_samples - seg_start_indices[seg_index]);
			}
			const uint32_t pose_bit_size = segment_headers[seg_index].animated_pose_bit_size;
			const uint32_t animated_byte_size = align_to(pose_bit_size * seg_num_samples, 8U) / 8U;
			if (animated_byte_size != 0U)
			{
				std::vector<uint8_t> be_animated(animated_byte_size, 0U);
				uint64_t bit_offset = 0U;
				for (uint32_t sample_index = 0U; sample_index < seg_num_samples; ++sample_index)
				{
					const uint8_t* fmt_ptr = format_per_track_data;
					if (is_rot_var)
					{
						for (uint32_t i = 0U; i < num_rot; ++i)
						{
							uint32_t bits = fmt_ptr[i] & 0x1FU;
							if (bits == 31U)
								bits = 32U;
							if (bits != 0U)
							{
								for (uint32_t c = 0U; c < 3U; ++c)
								{
									copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, bits);
									bit_offset += bits;
								}
							}
						}
						fmt_ptr += num_rot_padded;
					}
					else
					{
						for (uint32_t i = 0U; i < num_rot; ++i)
						{
							for (uint32_t c = 0U; c < num_rot_full_components; ++c)
							{
								copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, 32U);
								bit_offset += 32U;
							}
						}
					}

					if (is_trans_var)
					{
						for (uint32_t i = 0U; i < num_trans; ++i)
						{
							uint32_t bits = fmt_ptr[i];
							if (bits == 31U)
								bits = 32U;
							if (bits != 0U)
							{
								for (uint32_t c = 0U; c < 3U; ++c)
								{
									copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, bits);
									bit_offset += bits;
								}
							}
						}
						fmt_ptr += num_trans;
					}
					else
					{
						for (uint32_t i = 0U; i < num_trans; ++i)
						{
							for (uint32_t c = 0U; c < 3U; ++c)
							{
								copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, 32U);
								bit_offset += 32U;
							}
						}
					}

					if (is_scale_var)
					{
						for (uint32_t i = 0U; i < num_scale; ++i)
						{
							uint32_t bits = fmt_ptr[i];
							if (bits == 31U)
								bits = 32U;
							if (bits != 0U)
							{
								for (uint32_t c = 0U; c < num_scale_components; ++c)
								{
									copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, bits);
									bit_offset += bits;
								}
							}
						}
					}
					else
					{
						for (uint32_t i = 0U; i < num_scale; ++i)
						{
							for (uint32_t c = 0U; c < num_scale_components; ++c)
							{
								copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, 32U);
								bit_offset += 32U;
							}
						}
					}
				}
				REQUIRE(bit_offset == uint64_t(pose_bit_size) * seg_num_samples);
				std::memcpy(animated_data, be_animated.data(), animated_byte_size);
			}
		}

		// Convert drop-component constant rotations from 8-wide SoA (v02_03_99_0) back to 4-wide SoA (v02_02_00)
		const uint32_t num_const_rot = transform_header.num_constant_rotation_samples;
		if (get_rotation_variant(rot_format) != rotation_variant8::quat && num_const_rot != 0U)
		{
			uint8_t* constant_data = transform_header.get_constant_track_data();
			std::vector<uint32_t> raw_x(num_const_rot);
			std::vector<uint32_t> raw_y(num_const_rot);
			std::vector<uint32_t> raw_z(num_const_rot);

			for (uint32_t group_start = 0U; group_start < num_const_rot; group_start += 8U)
			{
				const uint32_t remaining = num_const_rot - group_start;
				const uint32_t group_size = remaining < 8U ? remaining : 8U;
				const uint8_t* group_ptr = constant_data + group_start * 3U * sizeof(uint32_t);
				for (uint32_t i = 0U; i < group_size; ++i)
				{
#if ACL_IMPL_CONSTANT_ROTATION_LAYOUT_VARIANT == 1
					const uint32_t slot = (group_size == 8U) ? ((i >> 1U) | ((i & 1U) << 2U)) : i;
#else
					const uint32_t slot = i;
#endif
					std::memcpy(&raw_x[group_start + i], group_ptr + (slot + group_size * 0U) * sizeof(uint32_t), sizeof(uint32_t));
					std::memcpy(&raw_y[group_start + i], group_ptr + (slot + group_size * 1U) * sizeof(uint32_t), sizeof(uint32_t));
					std::memcpy(&raw_z[group_start + i], group_ptr + (slot + group_size * 2U) * sizeof(uint32_t), sizeof(uint32_t));
				}
			}

			for (uint32_t group_start = 0U; group_start < num_const_rot; group_start += 4U)
			{
				const uint32_t remaining = num_const_rot - group_start;
				const uint32_t group_size = remaining < 4U ? remaining : 4U;
				uint8_t* group_ptr = constant_data + group_start * 3U * sizeof(uint32_t);
				for (uint32_t i = 0U; i < group_size; ++i)
				{
					std::memcpy(group_ptr + (i + group_size * 0U) * sizeof(uint32_t), &raw_x[group_start + i], sizeof(uint32_t));
					std::memcpy(group_ptr + (i + group_size * 1U) * sizeof(uint32_t), &raw_y[group_start + i], sizeof(uint32_t));
					std::memcpy(group_ptr + (i + group_size * 2U) * sizeof(uint32_t), &raw_z[group_start + i], sizeof(uint32_t));
				}
			}
		}

		// Reverse packed sub-track types from LSB-first to MSB-first
		const uint32_t num_sub_tracks_per_bone = v2_header.get_has_scale() ? 3U : 2U;
		const uint32_t num_sub_track_entries = ((num_tracks + k_num_sub_tracks_per_packed_entry - 1U) / k_num_sub_tracks_per_packed_entry) * num_sub_tracks_per_bone;
		packed_sub_track_types* sub_track_types = transform_header.get_sub_track_types();
		for (uint32_t entry_index = 0U; entry_index < num_sub_track_entries; ++entry_index)
			sub_track_types[entry_index].types = reverse_packed_sub_track_types(sub_track_types[entry_index].types);

		// Rewrite header to v02_02_00 and recompute hash
		tracks_header_v1_t v1_header = {};
		v1_header.tag = v2_header.tag;
		v1_header.version = compressed_tracks_version16::v02_02_00;
		v1_header.algorithm_type = algorithm_type8::uniformly_sampled;
		v1_header.track_type = track_type;
		v1_header.num_tracks = num_tracks;
		v1_header.num_samples = v2_header.num_samples;
		v1_header.sample_rate = float(v2_header.get_sample_rate());
		v1_header.misc_packed.value = v2_header.misc_packed.value & ~(0xFFU << 21U);
		std::memcpy(raw_bytes + sizeof(raw_buffer_header), &v1_header, sizeof(v1_header));

		raw_buffer_header* buf_header = reinterpret_cast<raw_buffer_header*>(raw_bytes);
		buf_header->hash = hash32(raw_bytes + sizeof(raw_buffer_header), buf_header->size - sizeof(raw_buffer_header));
	}

	// Converts any v02_03_99_0 scalar clip (regular or extended samples) to v02_02_00 in-place.
	void convert_scalar_clip_v23_to_v22(compressed_tracks* tracks)
	{
		uint8_t* raw_bytes = reinterpret_cast<uint8_t*>(tracks);
		tracks_header_v2_t v2_header = {};
		std::memcpy(&v2_header, raw_bytes + sizeof(raw_buffer_header), sizeof(v2_header));

		const track_type8 track_type = v2_header.get_track_type();
		const uint32_t num_tracks = v2_header.num_tracks;
		const uint32_t num_samples = v2_header.num_samples;
		const uint32_t num_components = get_track_num_sample_elements(track_type);

		const scalar_tracks_header& scalar_header = get_scalar_tracks_header(*tracks);
		const track_metadata* metadata = scalar_header.get_track_metadata();
		uint8_t* animated_data = const_cast<uint8_t*>(scalar_header.get_track_animated_values());

		uint64_t total_bits = 0U;
		for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
		{
			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				const uint8_t bit_rate = metadata[track_index].get_bit_rate();
				if (bit_rate == 0U)
					continue;
				if (metadata[track_index].get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed)
					total_bits += k_num_sample_interpolator_bits;
				total_bits += uint64_t(get_num_bits_at_bit_rate(bit_rate)) * num_components;
			}
		}

		const uint32_t animated_byte_size = align_to(uint32_t(total_bits), 8U) / 8U;
		if (animated_byte_size != 0U)
		{
			std::vector<uint8_t> be_animated(animated_byte_size, 0U);
			uint64_t bit_offset = 0U;
			for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
			{
				for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
				{
					const uint8_t bit_rate = metadata[track_index].get_bit_rate();
					if (bit_rate == 0U)
						continue;
					if (metadata[track_index].get_sample_interpolation_mode() == sample_interpolation_mode_t::mixed)
					{
						copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, k_num_sample_interpolator_bits);
						bit_offset += k_num_sample_interpolator_bits;
					}
					const uint32_t num_bits = get_num_bits_at_bit_rate(bit_rate);
					for (uint32_t comp = 0U; comp < num_components; ++comp)
					{
						copy_field_le_to_be(be_animated.data(), animated_data, bit_offset, num_bits);
						bit_offset += num_bits;
					}
				}
			}
			REQUIRE(bit_offset == total_bits);
			std::memcpy(animated_data, be_animated.data(), animated_byte_size);
		}

		tracks_header_v1_t v1_header = {};
		v1_header.tag = v2_header.tag;
		v1_header.version = compressed_tracks_version16::v02_02_00;
		v1_header.algorithm_type = algorithm_type8::uniformly_sampled;
		v1_header.track_type = track_type;
		v1_header.num_tracks = num_tracks;
		v1_header.num_samples = num_samples;
		v1_header.sample_rate = float(v2_header.get_sample_rate());
		v1_header.misc_packed.value = v2_header.misc_packed.value & ~(0xFFU << 21U);
		std::memcpy(raw_bytes + sizeof(raw_buffer_header), &v1_header, sizeof(v1_header));

		raw_buffer_header* buf_header = reinterpret_cast<raw_buffer_header*>(raw_bytes);
		buf_header->hash = hash32(raw_bytes + sizeof(raw_buffer_header), buf_header->size - sizeof(raw_buffer_header));
	}

	track_array_vqvf build_sample_vqvf_tracks(iallocator& allocator, uint32_t num_tracks, uint32_t num_samples, double sample_rate, float phase_offset)
	{
		track_array_vqvf raw_tracks(allocator, num_tracks);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			track_desc_transformf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;
			desc.shell_distance = 1.0F;

			track_vqvf track_ = track_vqvf::make_reserve(desc, allocator, num_samples, sample_rate);
			for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
			{
				const float phase = phase_offset + float(sample_index) * 0.21F + float(track_index) * 0.63F;
				const rtm::quatf rot = rtm::quat_from_euler(0.7F * std::sin(phase), 0.5F * std::cos(phase * 0.8F), 0.3F * std::sin(phase * 1.4F));
				const rtm::vector4f trans = rtm::vector_set(
					std::sin(phase) * 4.0F + float(track_index),
					std::cos(phase * 0.6F) * 2.5F,
					float(sample_index) * 0.15F - 1.0F);
				const rtm::vector4f scale = rtm::vector_set(
					1.0F + 0.25F * std::sin(phase),
					1.0F + 0.15F * std::cos(phase * 0.9F),
					1.0F + 0.10F * std::sin(phase * 1.3F));
				track_[sample_index] = rtm::vqv_set(rot, trans, scale);
			}
			raw_tracks[track_index] = std::move(track_);
		}
		return raw_tracks;
	}
}

TEST_CASE("little endian transform formats and v0/v1 parity", "[compression][decompression][endian]")
{
	ansi_allocator allocator;

	const uint32_t num_tracks = 5U;
	const uint32_t num_samples = 16U;
	const double sample_rate = 30.0;

	const track_array_vqvf raw_tracks = build_sample_vqvf_tracks(allocator, num_tracks, num_samples, sample_rate, 0.0F);

	const rotation_format8 rot_formats[] = {
		rotation_format8::quatf_full,
		rotation_format8::quatf_drop_w_full,
		rotation_format8::quatf_drop_largest_full,
		rotation_format8::quatf_drop_w_variable,
		rotation_format8::quatf_drop_largest_variable,
	};

	const vector_format8 vec_formats[] = {
		vector_format8::vector3f_full,
		vector_format8::vector3f_variable,
	};

	for (rotation_format8 rot_format : rot_formats)
	{
		for (vector_format8 vec_format : vec_formats)
		{
			compression_settings settings = get_default_compression_settings();
			settings.rotation_format = rot_format;
			settings.translation_format = vec_format;
			settings.scale_format = vec_format;
			settings.keyframe_stripping.strip_trivial = false;

			output_stats stats;
			compressed_tracks* tracks = nullptr;
			const error_result compress_err = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
			INFO("rot_format=" << int(rot_format) << " vec_format=" << int(vec_format) << " error=" << compress_err.c_str());
			REQUIRE(compress_err.empty());
			REQUIRE(tracks != nullptr);
			REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_03_99_0);

			decompression_context<all_transform_settings_any_t> any_v23_ctx;
			decompression_context<all_transform_settings_v23_t> v23_ctx;
			REQUIRE(any_v23_ctx.initialize(*tracks));
			REQUIRE(v23_ctx.initialize(*tracks));

			debug_track_writer writer_any_v23(allocator, track_type8::vqvf, num_tracks);
			debug_track_writer writer_v23(allocator, track_type8::vqvf, num_tracks);
			debug_track_writer writer_single_v23(allocator, track_type8::vqvf, num_tracks);

			const double sample_time = 7.35 / sample_rate;
			any_v23_ctx.seek(sample_time, sample_rounding_policy::none);
			any_v23_ctx.decompress_tracks(writer_any_v23);
			v23_ctx.seek(sample_time, sample_rounding_policy::none);
			v23_ctx.decompress_tracks(writer_v23);
			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
				v23_ctx.decompress_track(track_index, writer_single_v23);

			// Convert to v02_02_00 (BE) and verify exact parity with v1 (LE)
			convert_transform_clip_v23_to_v22(tracks);
			REQUIRE(tracks->is_valid(true).empty());
			REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_02_00);

			decompression_context<all_transform_settings_any_t> any_v22_ctx;
			decompression_context<all_transform_settings_v22_t> v22_ctx;
			REQUIRE(any_v22_ctx.initialize(*tracks));
			REQUIRE(v22_ctx.initialize(*tracks));

			debug_track_writer writer_any_v22(allocator, track_type8::vqvf, num_tracks);
			debug_track_writer writer_v22(allocator, track_type8::vqvf, num_tracks);
			debug_track_writer writer_single_v22(allocator, track_type8::vqvf, num_tracks);

			any_v22_ctx.seek(sample_time, sample_rounding_policy::none);
			any_v22_ctx.decompress_tracks(writer_any_v22);
			v22_ctx.seek(sample_time, sample_rounding_policy::none);
			v22_ctx.decompress_tracks(writer_v22);
			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
				v22_ctx.decompress_track(track_index, writer_single_v22);

			for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			{
				const rtm::vqvf ref = writer_v23.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_any_v23 = writer_any_v23.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_single_v23 = writer_single_v23.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_any_v22 = writer_any_v22.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_v22 = writer_v22.get_vqvf_tracks()[track_index];
				const rtm::vqvf got_single_v22 = writer_single_v22.get_vqvf_tracks()[track_index];

				CHECK(rtm::quat_near_equal(ref.rotation, got_any_v23.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.translation, got_any_v23.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.scale, got_any_v23.scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(ref.rotation, got_single_v23.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.translation, got_single_v23.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.scale, got_single_v23.scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(ref.rotation, got_any_v22.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.translation, got_any_v22.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.scale, got_any_v22.scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(ref.rotation, got_v22.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.translation, got_v22.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.scale, got_v22.scale, 1.0E-5F));

				CHECK(rtm::quat_near_equal(ref.rotation, got_single_v22.rotation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.translation, got_single_v22.translation, 1.0E-5F));
				CHECK(rtm::vector_all_near_equal3(ref.scale, got_single_v22.scale, 1.0E-5F));
			}

			allocator.deallocate(tracks, tracks->get_size());
		}
	}
}

TEST_CASE("little endian scalar formats, extended samples, and convert_track_list v0/v1 parity", "[compression][decompression][endian]")
{
	ansi_allocator allocator;

	const uint32_t num_tracks = 3U;
	const uint32_t num_samples = 12U;
	const double sample_rate = 30.0;

	const scalar_format8 scalar_formats[] = {
		scalar_format8::scalarf_full,
		scalar_format8::scalarf_variable,
	};

	for (scalar_format8 scalar_format : scalar_formats)
	{
		track_array_float3f_ex raw_tracks(allocator, num_tracks);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			track_desc_scalarf desc;
			desc.output_index = track_index;
			desc.precision = 0.0001F;

			track_float3f_ex track_ = track_float3f_ex::make_reserve(desc, allocator, num_samples, sample_rate);
			for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
			{
				const sample_interpolator_t interp = ((sample_index + track_index) % 2U == 0U) ? sample_interpolator_t::constant : sample_interpolator_t::linear;
				const float phase = float(sample_index) * 0.3F + float(track_index);
				track_[sample_index].interpolator = interp;
				track_[sample_index].value = rtm::float3f{ std::sin(phase) * 3.0F, std::cos(phase) * 2.0F, float(sample_index) * 0.5F };
			}
			raw_tracks[track_index] = std::move(track_);
		}

		compression_settings settings = get_default_compression_settings();
		settings.scalar_format = scalar_format;
		settings.metadata.include_track_descriptions = true;

		output_stats stats;
		compressed_tracks* tracks = nullptr;
		const error_result compress_err = compress_track_list(allocator, raw_tracks, settings, tracks, stats);
		INFO("scalar_format=" << int(scalar_format) << " error=" << compress_err.c_str());
		REQUIRE(compress_err.empty());
		REQUIRE(tracks != nullptr);
		REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_03_99_0);

		// Verify v1 decompression and convert_track_list (which reads sample interpolators directly)
		decompression_context<default_scalar_decompression_settings> any_v23_ctx;
		decompression_context<all_scalar_settings_v23_t> v23_ctx;
		REQUIRE(any_v23_ctx.initialize(*tracks));
		REQUIRE(v23_ctx.initialize(*tracks));

		debug_track_writer writer_any_v23(allocator, track_type8::float3f, num_tracks);
		debug_track_writer writer_v23(allocator, track_type8::float3f, num_tracks);
		debug_track_writer writer_single_v23(allocator, track_type8::float3f, num_tracks);

		const double sample_time = 4.4 / sample_rate;
		any_v23_ctx.seek(sample_time, sample_rounding_policy::none);
		any_v23_ctx.decompress_tracks(writer_any_v23);
		v23_ctx.seek(sample_time, sample_rounding_policy::none);
		v23_ctx.decompress_tracks(writer_v23);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			v23_ctx.decompress_track(track_index, writer_single_v23);

		track_array converted_v23;
		const error_result conv_v23_err = convert_track_list(allocator, *tracks, converted_v23);
		INFO("convert_v23 error=" << conv_v23_err.c_str());
		REQUIRE(conv_v23_err.empty());
		const track_array_float3f_ex& converted_v23_ex = track_array_cast<track_array_float3f_ex>(converted_v23);

		// Convert to legacy v02_02_00 (BE) and verify exact parity across decompression and convert_track_list
		convert_scalar_clip_v23_to_v22(tracks);
		REQUIRE(tracks->is_valid(true).empty());
		REQUIRE(tracks->get_version() == compressed_tracks_version16::v02_02_00);

		decompression_context<default_scalar_decompression_settings> any_v22_ctx;
		decompression_context<all_scalar_settings_v22_t> v22_ctx;
		REQUIRE(any_v22_ctx.initialize(*tracks));
		REQUIRE(v22_ctx.initialize(*tracks));

		debug_track_writer writer_any_v22(allocator, track_type8::float3f, num_tracks);
		debug_track_writer writer_v22(allocator, track_type8::float3f, num_tracks);
		debug_track_writer writer_single_v22(allocator, track_type8::float3f, num_tracks);

		any_v22_ctx.seek(sample_time, sample_rounding_policy::none);
		any_v22_ctx.decompress_tracks(writer_any_v22);
		v22_ctx.seek(sample_time, sample_rounding_policy::none);
		v22_ctx.decompress_tracks(writer_v22);
		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
			v22_ctx.decompress_track(track_index, writer_single_v22);

		track_array converted_v22;
		const error_result conv_v22_err = convert_track_list(allocator, *tracks, converted_v22);
		INFO("convert_v22 error=" << conv_v22_err.c_str());
		REQUIRE(conv_v22_err.empty());
		const track_array_float3f_ex& converted_v22_ex = track_array_cast<track_array_float3f_ex>(converted_v22);

		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			const rtm::vector4f ref_v = writer_v23.read_float3(track_index);
			const rtm::vector4f f_any_v23 = writer_any_v23.read_float3(track_index);
			const rtm::vector4f f_single_v23 = writer_single_v23.read_float3(track_index);
			const rtm::vector4f f_any_v22 = writer_any_v22.read_float3(track_index);
			const rtm::vector4f f_v22 = writer_v22.read_float3(track_index);
			const rtm::vector4f f_single_v22 = writer_single_v22.read_float3(track_index);

			CHECK(rtm::vector_all_near_equal3(ref_v, f_any_v23, 1.0E-5F));
			CHECK(rtm::vector_all_near_equal3(ref_v, f_single_v23, 1.0E-5F));
			CHECK(rtm::vector_all_near_equal3(ref_v, f_any_v22, 1.0E-5F));
			CHECK(rtm::vector_all_near_equal3(ref_v, f_v22, 1.0E-5F));
			CHECK(rtm::vector_all_near_equal3(ref_v, f_single_v22, 1.0E-5F));

			for (uint32_t sample_index = 0U; sample_index < num_samples; ++sample_index)
			{
				CHECK(converted_v23_ex[track_index][sample_index].interpolator == raw_tracks[track_index][sample_index].interpolator);
				CHECK(converted_v22_ex[track_index][sample_index].interpolator == raw_tracks[track_index][sample_index].interpolator);
			}
		}

		allocator.deallocate(tracks, tracks->get_size());
	}
}

TEST_CASE("database with mixed v02_02_00 BE and v02_03_99_0 LE clips", "[compression][decompression][database][endian]")
{
	ansi_allocator allocator;

	const uint32_t num_tracks = 4U;
	const uint32_t num_samples = 48U;	// Multiple segments so frames move into database tiers
	const double sample_rate = 30.0;

	const track_array_vqvf raw_tracks0 = build_sample_vqvf_tracks(allocator, num_tracks, num_samples, sample_rate, 0.0F);
	const track_array_vqvf raw_tracks1 = build_sample_vqvf_tracks(allocator, num_tracks, num_samples, sample_rate, 1.5F);

	compression_settings settings = get_default_compression_settings();
	settings.enable_database_support = true;
	settings.keyframe_stripping.strip_trivial = false;
	settings.metadata.include_contributing_error = true;

	output_stats stats;
	compressed_tracks* clip_le = nullptr;
	compressed_tracks* clip_be = nullptr;
	REQUIRE(compress_track_list(allocator, raw_tracks0, settings, clip_le, stats).empty());
	REQUIRE(compress_track_list(allocator, raw_tracks1, settings, clip_be, stats).empty());
	REQUIRE(clip_le != nullptr);
	REQUIRE(clip_be != nullptr);

	// Convert clip_be to legacy v02_02_00 (BE) while keeping clip_le on v02_03_99_0 (LE)
	convert_transform_clip_v23_to_v22(clip_be);
	REQUIRE(clip_le->is_valid(true).empty());
	REQUIRE(clip_be->is_valid(true).empty());
	REQUIRE(clip_le->get_version() == compressed_tracks_version16::v02_03_99_0);
	REQUIRE(clip_be->get_version() == compressed_tracks_version16::v02_02_00);

	// Build a single database containing both clips
	compression_database_settings db_settings;
	db_settings.max_chunk_size = 1024U * 1024U;
	db_settings.medium_importance_tier_proportion = 0.4F;
	db_settings.low_importance_tier_proportion = 0.4F;

	const compressed_tracks* input_clips[2] = { clip_le, clip_be };
	compressed_tracks* db_clips[2] = { nullptr, nullptr };
	compressed_database* database = nullptr;
	const error_result db_err = build_database(allocator, db_settings, input_clips, 2U, db_clips, database);
	INFO("build_database error=" << db_err.c_str());
	REQUIRE(db_err.empty());
	REQUIRE(database != nullptr);
	REQUIRE(db_clips[0] != nullptr);
	REQUIRE(db_clips[1] != nullptr);
	CHECK(db_clips[0]->get_version() == compressed_tracks_version16::v02_03_99_0);
	CHECK(db_clips[1]->get_version() == compressed_tracks_version16::v02_02_00);
	CHECK(database->contains(*db_clips[0]));
	CHECK(database->contains(*db_clips[1]));

	database_context<debug_database_settings> db_ctx;
	REQUIRE(db_ctx.initialize(allocator, *database));

	// Verify both the LE clip and the BE clip match their pre-database references across every frame
	decompression_context<all_transform_settings_any_t> ref_le_ctx;
	decompression_context<all_transform_settings_any_t> db_le_ctx;
	decompression_context<all_transform_settings_any_t> ref_be_ctx;
	decompression_context<all_transform_settings_any_t> db_be_ctx;
	REQUIRE(ref_le_ctx.initialize(*clip_le));
	REQUIRE(db_le_ctx.initialize(*db_clips[0], db_ctx));
	REQUIRE(ref_be_ctx.initialize(*clip_be));
	REQUIRE(db_be_ctx.initialize(*db_clips[1], db_ctx));

	debug_track_writer writer_ref_le(allocator, track_type8::vqvf, num_tracks);
	debug_track_writer writer_db_le(allocator, track_type8::vqvf, num_tracks);
	debug_track_writer writer_ref_be(allocator, track_type8::vqvf, num_tracks);
	debug_track_writer writer_db_be(allocator, track_type8::vqvf, num_tracks);

	for (uint32_t sample_index = 0U; sample_index < num_samples; sample_index += 3U)
	{
		const double sample_time = double(sample_index) / sample_rate;
		ref_le_ctx.seek(sample_time, sample_rounding_policy::none);
		ref_le_ctx.decompress_tracks(writer_ref_le);
		db_le_ctx.seek(sample_time, sample_rounding_policy::none);
		db_le_ctx.decompress_tracks(writer_db_le);

		ref_be_ctx.seek(sample_time, sample_rounding_policy::none);
		ref_be_ctx.decompress_tracks(writer_ref_be);
		db_be_ctx.seek(sample_time, sample_rounding_policy::none);
		db_be_ctx.decompress_tracks(writer_db_be);

		for (uint32_t track_index = 0U; track_index < num_tracks; ++track_index)
		{
			const rtm::vqvf ref_le = writer_ref_le.get_vqvf_tracks()[track_index];
			const rtm::vqvf got_le = writer_db_le.get_vqvf_tracks()[track_index];
			CHECK(rtm::quat_near_equal(ref_le.rotation, got_le.rotation, 1.0E-5F));
			CHECK(rtm::vector_all_near_equal3(ref_le.translation, got_le.translation, 1.0E-5F));
			CHECK(rtm::vector_all_near_equal3(ref_le.scale, got_le.scale, 1.0E-5F));

			const rtm::vqvf ref_be = writer_ref_be.get_vqvf_tracks()[track_index];
			const rtm::vqvf got_be = writer_db_be.get_vqvf_tracks()[track_index];
			CHECK(rtm::quat_near_equal(ref_be.rotation, got_be.rotation, 1.0E-5F));
			CHECK(rtm::vector_all_near_equal3(ref_be.translation, got_be.translation, 1.0E-5F));
			CHECK(rtm::vector_all_near_equal3(ref_be.scale, got_be.scale, 1.0E-5F));
		}
	}

	db_ctx.reset();
	allocator.deallocate(database, database->get_size());
	allocator.deallocate(db_clips[0], db_clips[0]->get_size());
	allocator.deallocate(db_clips[1], db_clips[1]->get_size());
	allocator.deallocate(clip_le, clip_le->get_size());
	allocator.deallocate(clip_be, clip_be->get_size());
}

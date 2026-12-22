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
#include <acl/compression/pre_process.h>
#include <acl/compression/track_array.h>
#include <acl/compression/track_error.h>
#include <acl/compression/transform_adapters.h>
#include <acl/compression/transform_error_metrics.h>
#include <acl/compression/transform_metrics.h>
#include <acl/core/ansi_allocator.h>
#include <acl/core/impl/debug_track_writer.h>
#include <acl/decompression/decompress.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqmf.h>
#include <rtm/vqsf.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <limits>
#include <cstdint>
#include <utility>

// Some tests compress a clip with two code paths that do the same math and compare the compressed data.
// The compiler inlines the functions in each code path, and the data is equal only when each operation rounds the same way:
//    - GCC uses -ffp-contract=fast by default and the headers do not disable contraction with GCC.
//      When the target has FMA, GCC can merge a multiply and an add into one FMA instruction in one code path only.
//    - With x87 (for example GCC on 32-bit x86), a register keeps more precision than float32.
//      Each code path can round at other points.
#if defined(RTM_COMPILER_GCC) && (defined(__FP_FAST_FMAF) || defined(__FP_FAST_FMA))
	#define ACL_TEST_CODE_PATHS_GIVE_SAME_BITS 0
#elif !defined(FLT_EVAL_METHOD) || FLT_EVAL_METHOD != 0
	#define ACL_TEST_CODE_PATHS_GIVE_SAME_BITS 0
#else
	#define ACL_TEST_CODE_PATHS_GIVE_SAME_BITS 1
#endif

using namespace acl;

namespace
{
	constexpr uint32_t k_num_transforms = 5;
	constexpr uint32_t k_num_samples = 40;
	constexpr double k_sample_rate = 30.0;
	constexpr float k_precision = 0.001F;

	enum class scale_kind
	{
		none,
		uniform,
		non_uniform,
	};

	track_desc_transformf make_desc(uint32_t transform_index)
	{
		track_desc_transformf desc;
		desc.output_index = transform_index;
		desc.parent_index = transform_index == 0 ? k_invalid_track_index : (transform_index - 1);
		desc.precision = k_precision;
		desc.shell_distance = 3.0F;
		return desc;
	}

	rtm::vector4f get_scale(scale_kind kind, uint32_t transform_index, float alpha)
	{
		const float offset = float(transform_index) * 0.3F;
		switch (kind)
		{
		case scale_kind::none:		return rtm::vector_set(1.0F);
		case scale_kind::uniform:	return rtm::vector_set(1.0F + 0.5F * alpha + 0.1F * offset);
		default:					return rtm::vector_set(1.0F + alpha, 1.5F - (0.5F * alpha), 0.8F + offset);
		}
	}

	// A chain of transforms with animated rotations, translations, and scales
	track_array_vqvf make_vqv_clip(iallocator& allocator, scale_kind kind)
	{
		track_array_vqvf track_list(allocator, k_num_transforms);

		for (uint32_t transform_index = 0; transform_index < k_num_transforms; ++transform_index)
		{
			track_vqvf track = track_vqvf::make_reserve(make_desc(transform_index), allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
			{
				const float alpha = float(sample_index) / float(k_num_samples - 1);
				const float offset = float(transform_index) * 0.3F;
				track[sample_index].rotation = rtm::quat_from_euler(alpha + offset, 0.5F * alpha, 0.2F + offset);
				track[sample_index].translation = rtm::vector_set(1.0F + alpha, offset, 2.0F * alpha);
				track[sample_index].scale = get_scale(kind, transform_index, alpha);
			}

			track_list[transform_index] = std::move(track);
		}

		return track_list;
	}

	// The same clip as 'make_vqv_clip' with a uniform scale, as VQS tracks
	track_array_vqsf make_vqs_clip(iallocator& allocator)
	{
		const track_array_vqvf vqv_track_list = make_vqv_clip(allocator, scale_kind::uniform);
		track_array_vqsf track_list(allocator, k_num_transforms);

		for (uint32_t transform_index = 0; transform_index < k_num_transforms; ++transform_index)
		{
			const track_vqvf& vqv_track = vqv_track_list[transform_index];
			track_vqsf track = track_vqsf::make_reserve(make_desc(transform_index), allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
			{
				const rtm::vqvf& sample = vqv_track[sample_index];
				const float scale = rtm::vector_get_x(sample.scale);
				track[sample_index] = rtm::vqs_set(sample.rotation, sample.translation, scale);
			}

			track_list[transform_index] = std::move(track);
		}

		return track_list;
	}

	// A base pose with a non-uniform scale for the additive clips
	track_array_vqvf make_base(iallocator& allocator)
	{
		track_array_vqvf base_track_list(allocator, k_num_transforms);

		for (uint32_t transform_index = 0; transform_index < k_num_transforms; ++transform_index)
		{
			const float base_offset = float(transform_index) * 0.2F;
			const rtm::vqvf base_transform = rtm::vqv_set(rtm::quat_from_euler(0.2F, base_offset, 0.1F), rtm::vector_set(0.5F, 0.0F, 0.2F), rtm::vector_set(1.2F, 0.9F, 1.1F));
			base_track_list[transform_index] = track_vqvf::make_copy(make_desc(transform_index), allocator, &base_transform, 1, k_sample_rate);
		}

		return base_track_list;
	}

	compressed_tracks* compress(iallocator& allocator, const track_array& track_list, const compression_settings& settings, const track_array* base_track_list, additive_clip_format8 additive_format)
	{
		output_stats stats;
		compressed_tracks* compressed_tracks_ = nullptr;

		error_result result;
		if (base_track_list != nullptr)
		{
			transform_base_desc_t transform_base;
			transform_base.format = additive_format;
			transform_base.tracks = base_track_list;
			result = compress_track_list(allocator, track_list, settings, transform_base, compressed_tracks_, stats);
		}
		else
			result = compress_track_list(allocator, track_list, settings, compressed_tracks_, stats);

		REQUIRE(result.empty());
		REQUIRE(compressed_tracks_ != nullptr);
		REQUIRE(compressed_tracks_->is_valid(true).empty());
		return compressed_tracks_;
	}

	// Measures the error as compression does with these settings
	float measure_error(iallocator& allocator, const track_array& track_list, const compressed_tracks& tracks, const compression_settings& settings, const track_array* base_track_list, additive_clip_format8 additive_format)
	{
		decompression_context<debug_transform_decompression_settings> context;
		REQUIRE(context.initialize(tracks));

		transform_base_desc_t transform_base;
		if (base_track_list != nullptr)
		{
			transform_base.format = additive_format;
			transform_base.tracks = base_track_list;
		}

		const track_error error = calculate_compression_error(allocator, track_list, context, settings, transform_base);

		return error.error;
	}

	// The legacy error metrics are deprecated
	ACL_IMPL_DEPRECATION_WARNING_PUSH
	itransform_error_metric* create_legacy_vqvf_metric(iallocator& allocator, additive_clip_format8 additive_format)
	{
		switch (additive_format)
		{
		case additive_clip_format8::additive1:		return allocate_type<additive_vqvf_transform_error_metric<additive_clip_format8::additive1>>(allocator);
		case additive_clip_format8::none:
		default:									return allocate_type<vqvf_transform_error_metric>(allocator);
		}
	}
	ACL_IMPL_DEPRECATION_WARNING_POP

	// A custom adapter that checks the arguments of each conversion, then forwards to the VQM adapter
	// A raw transform must be the raw sample at its transform index and at its sample index in the clip
	struct checking_adapter final : public itransform_adapter
	{
		vqmf_transform_adapter builtin_adapter;
		const track_array_vqvf* raw_tracks = nullptr;

		mutable uint32_t num_raw_conversions = 0;
		mutable uint32_t num_lossy_conversions = 0;
		mutable uint32_t num_invalid_arguments = 0;
		mutable uint32_t num_raw_mismatches = 0;
		mutable uint32_t max_sample_index = 0;

		void reset_counters()
		{
			num_raw_conversions = 0;
			num_lossy_conversions = 0;
			num_invalid_arguments = 0;
			num_raw_mismatches = 0;
			max_sample_index = 0;
		}

		virtual const char* get_name() const override { return "checking_adapter"; }
		virtual size_t get_transform_size() const override { return builtin_adapter.get_transform_size(); }
		virtual bool is_associative() const override { return builtin_adapter.is_associative(); }
		virtual void identity(void* out_transform) const override { builtin_adapter.identity(out_transform); }
		virtual void mul(const void* lhs, const void* rhs, void* out_transform) const override { builtin_adapter.mul(lhs, rhs, out_transform); }

		virtual void RTM_SIMD_CALL mul_point3_x4(
			rtm::vector4f_arg0 point_xxxx, rtm::vector4f_arg1 point_yyyy, rtm::vector4f_arg2 point_zzzz,
			const void* transform,
			rtm::vector4f& out_result_xxxx, rtm::vector4f& out_result_yyyy, rtm::vector4f& out_result_zzzz) const override
		{
			builtin_adapter.mul_point3_x4(point_xxxx, point_yyyy, point_zzzz, transform, out_result_xxxx, out_result_yyyy, out_result_zzzz);
		}

		virtual void convert_transforms(const convert_transforms_args& args, void* out_transforms) const override
		{
			const uint32_t num_tracks = raw_tracks->get_num_tracks();
			const uint32_t num_samples = raw_tracks->get_num_samples_per_track();

			if (args.num_transforms != num_tracks || args.sample_index >= num_samples)
				num_invalid_arguments++;
			else
				max_sample_index = std::max(max_sample_index, args.sample_index);

			for (uint32_t dirty_transform_index = 0; dirty_transform_index < args.num_dirty_transforms; ++dirty_transform_index)
			{
				const uint32_t transform_index = args.dirty_transform_indices[dirty_transform_index];
				if (transform_index >= args.num_transforms || transform_index >= num_tracks || args.sample_index >= num_samples)
				{
					num_invalid_arguments++;
					continue;
				}

				if (args.is_lossy)
				{
					num_lossy_conversions++;
					continue;
				}

				num_raw_conversions++;

				const track_vqvf& raw_track = (*raw_tracks)[transform_index];
				const rtm::vqvf& expected = raw_track[args.sample_index];
				const rtm::vqvf& actual = args.transforms[transform_index];

				const bool is_same_rotation = rtm::scalar_abs(rtm::quat_dot(expected.rotation, actual.rotation)) >= 0.99999F;
				const bool is_same_translation = rtm::vector_all_near_equal3(expected.translation, actual.translation, 1.0E-4F);
				const bool is_same_scale = rtm::vector_all_near_equal3(expected.scale, actual.scale, 1.0E-4F);
				if (!is_same_rotation || !is_same_translation || !is_same_scale)
					num_raw_mismatches++;
			}

			builtin_adapter.convert_transforms(args, out_transforms);
		}
	};

	// A custom adapter: VQM math through the interface, with the default 'local_to_object_space'
	struct custom_vqm_adapter final : public itransform_adapter
	{
		virtual const char* get_name() const override { return "custom_vqm_adapter"; }
		virtual size_t get_transform_size() const override { return sizeof(rtm::vqmf); }
		virtual bool is_associative() const override { return true; }

		virtual void convert_transforms(const convert_transforms_args& args, void* out_transforms) const override
		{
			rtm::vqmf* out_transforms_ = static_cast<rtm::vqmf*>(out_transforms);
			for (uint32_t dirty_transform_index = 0; dirty_transform_index < args.num_dirty_transforms; ++dirty_transform_index)
			{
				const uint32_t transform_index = args.dirty_transform_indices[dirty_transform_index];
				const rtm::vqvf& transform = args.transforms[transform_index];
				out_transforms_[transform_index] = rtm::vqm_set(transform.rotation, transform.translation, transform.scale);
			}
		}

		virtual void identity(void* out_transform) const override { *static_cast<rtm::vqmf*>(out_transform) = rtm::vqm_identity(); }

		virtual void mul(const void* lhs, const void* rhs, void* out_transform) const override
		{
			*static_cast<rtm::vqmf*>(out_transform) = rtm::vqm_normalize(rtm::vqm_mul(*static_cast<const rtm::vqmf*>(lhs), *static_cast<const rtm::vqmf*>(rhs)));
		}

		virtual void RTM_SIMD_CALL mul_point3_x4(
			rtm::vector4f_arg0 point_xxxx, rtm::vector4f_arg1 point_yyyy, rtm::vector4f_arg2 point_zzzz,
			const void* transform,
			rtm::vector4f& out_result_xxxx, rtm::vector4f& out_result_yyyy, rtm::vector4f& out_result_zzzz) const override
		{
			acl_impl::vqm_mul_point3_x4(point_xxxx, point_yyyy, point_zzzz, *static_cast<const rtm::vqmf*>(transform), out_result_xxxx, out_result_yyyy, out_result_zzzz);
		}
	};

	// A custom adapter that forwards each function to a built-in adapter
	// Both adapters run the same functions of the built-in adapter
	// Thus compression gives the exact same result with this adapter and with the built-in adapter
	template<class builtin_adapter_t>
	struct forwarding_adapter final : public itransform_adapter
	{
		builtin_adapter_t builtin_adapter;

		virtual const char* get_name() const override { return "forwarding_adapter"; }
		virtual size_t get_transform_size() const override { return builtin_adapter.get_transform_size(); }
		virtual bool is_associative() const override { return builtin_adapter.is_associative(); }
		virtual bool needs_conversion() const override { return builtin_adapter.needs_conversion(); }
		virtual void convert_transforms(const convert_transforms_args& args, void* out_transforms) const override { builtin_adapter.convert_transforms(args, out_transforms); }
		virtual void identity(void* out_transform) const override { builtin_adapter.identity(out_transform); }
		virtual void mul(const void* lhs, const void* rhs, void* out_transform) const override { builtin_adapter.mul(lhs, rhs, out_transform); }

		virtual void RTM_SIMD_CALL mul_point3_x4(
			rtm::vector4f_arg0 point_xxxx, rtm::vector4f_arg1 point_yyyy, rtm::vector4f_arg2 point_zzzz,
			const void* transform,
			rtm::vector4f& out_result_xxxx, rtm::vector4f& out_result_yyyy, rtm::vector4f& out_result_zzzz) const override
		{
			builtin_adapter.mul_point3_x4(point_xxxx, point_yyyy, point_zzzz, transform, out_result_xxxx, out_result_yyyy, out_result_zzzz);
		}
	};

	// A custom adapter: VQV math through the interface, the product is not associative
	// It uses rtm::vqvf, thus it needs no conversion
	struct custom_vqv_adapter final : public itransform_adapter
	{
		virtual const char* get_name() const override { return "custom_vqv_adapter"; }
		virtual size_t get_transform_size() const override { return sizeof(rtm::vqvf); }
		virtual bool is_associative() const override { return false; }
		virtual bool needs_conversion() const override { return false; }

		virtual void identity(void* out_transform) const override { *static_cast<rtm::vqvf*>(out_transform) = rtm::vqv_identity(); }

		virtual void mul(const void* lhs, const void* rhs, void* out_transform) const override
		{
			*static_cast<rtm::vqvf*>(out_transform) = rtm::vqv_normalize(rtm::vqv_mul(*static_cast<const rtm::vqvf*>(lhs), *static_cast<const rtm::vqvf*>(rhs)));
		}

		virtual void RTM_SIMD_CALL mul_point3_x4(
			rtm::vector4f_arg0 point_xxxx, rtm::vector4f_arg1 point_yyyy, rtm::vector4f_arg2 point_zzzz,
			const void* transform,
			rtm::vector4f& out_result_xxxx, rtm::vector4f& out_result_yyyy, rtm::vector4f& out_result_zzzz) const override
		{
			acl_impl::vqv_mul_point3_x4(point_xxxx, point_yyyy, point_zzzz, *static_cast<const rtm::vqvf*>(transform), out_result_xxxx, out_result_yyyy, out_result_zzzz);
		}
	};
}

// This test uses the deprecated legacy error metric of the settings
ACL_IMPL_DEPRECATION_WARNING_PUSH

TEST_CASE("transform runtime compression matches the legacy error metrics", "[compression][transform]")
{
	ansi_allocator allocator;

	const track_array_vqvf track_list = make_vqv_clip(allocator, scale_kind::non_uniform);
	const track_array_vqvf base_track_list = make_base(allocator);

	shell_transform_metric shell_metric;

	const additive_clip_format8 additive_formats[] = { additive_clip_format8::none, additive_clip_format8::additive1 };
	for (const additive_clip_format8 additive_format : additive_formats)
	{
		const track_array* base_track_list_ptr = additive_format != additive_clip_format8::none ? &base_track_list : nullptr;

		// VQV with the shell metric gives the same result as the legacy VQV error metric
		{
			itransform_error_metric* legacy_metric = create_legacy_vqvf_metric(allocator, additive_format);

			compression_settings legacy_settings = get_default_compression_settings();
			legacy_settings.error_metric = legacy_metric;

			compression_settings settings = get_default_compression_settings();
			settings.transform_runtime_type = transform_runtime_type_t::vqvf;
			settings.transform_metric = &shell_metric;

			compressed_tracks* legacy_tracks = compress(allocator, track_list, legacy_settings, base_track_list_ptr, additive_format);
			compressed_tracks* tracks = compress(allocator, track_list, settings, base_track_list_ptr, additive_format);

#if ACL_TEST_CODE_PATHS_GIVE_SAME_BITS
			CHECK(tracks->get_size() == legacy_tracks->get_size());
			CHECK(tracks->get_hash() == legacy_tracks->get_hash());
#else
			// The code paths can round other operations, thus we check only that each error is small
			CHECK(measure_error(allocator, track_list, *legacy_tracks, legacy_settings, base_track_list_ptr, additive_format) < 0.01F);
			CHECK(measure_error(allocator, track_list, *tracks, settings, base_track_list_ptr, additive_format) < 0.01F);
#endif

			allocator.deallocate(legacy_tracks, legacy_tracks->get_size());
			allocator.deallocate(tracks, tracks->get_size());
			deallocate_type(allocator, legacy_metric);
		}
	}
}

TEST_CASE("keyframe stripping with a legacy error metric without the bit rate algorithm v2", "[compression][transform]")
{
	ansi_allocator allocator;

	// The legacy matrix error metric does not support the bit rate algorithm v2
	// Thus compression finds the contributing error of each keyframe with the v1 data
	vqvf_matrix3x4f_transform_error_metric legacy_metric;
	REQUIRE(!legacy_metric.supports_bit_rate_algorithm_v2());

	const track_array_vqvf track_list = make_vqv_clip(allocator, scale_kind::non_uniform);

	compression_settings settings = get_default_compression_settings();
	settings.error_metric = &legacy_metric;

	compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

	settings.keyframe_stripping.proportion = 0.5F;

	compressed_tracks* stripped_tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

	// We strip half of the keyframes: the compressed tracks are smaller and the error is higher
	CHECK(stripped_tracks->get_size() < tracks->get_size());

	const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
	const float stripped_error = measure_error(allocator, track_list, *stripped_tracks, settings, nullptr, additive_clip_format8::none);
	CHECK(std::isfinite(stripped_error));
	CHECK(stripped_error >= error);

	allocator.deallocate(tracks, tracks->get_size());
	allocator.deallocate(stripped_tracks, stripped_tracks->get_size());
}

ACL_IMPL_DEPRECATION_WARNING_POP

TEST_CASE("transform runtime compression keeps the precision", "[compression][transform]")
{
	ansi_allocator allocator;

	const track_array_vqvf base_track_list = make_base(allocator);
	custom_vqm_adapter custom_adapter;
	shell_transform_metric shell_metric;

	struct test_case
	{
		scale_kind kind;
		transform_runtime_type_t type;
		itransform_adapter* custom_adapter;
		itransform_metric* metric;
	};

	const test_case test_cases[] =
	{
		// Without scale: VQ with the precise metric
		{ scale_kind::none, transform_runtime_type_t::automatic, nullptr, nullptr },
		{ scale_kind::none, transform_runtime_type_t::vqmf, nullptr, nullptr },
		// With scale: VQM, VQV, and matrices with the shell metric
		{ scale_kind::non_uniform, transform_runtime_type_t::automatic, nullptr, nullptr },
		{ scale_kind::non_uniform, transform_runtime_type_t::vqvf, nullptr, nullptr },
		{ scale_kind::non_uniform, transform_runtime_type_t::matrix3x4f, nullptr, nullptr },
		// A custom adapter uses the bit rate algorithm v1
		{ scale_kind::non_uniform, transform_runtime_type_t::custom, &custom_adapter, nullptr },
		{ scale_kind::none, transform_runtime_type_t::custom, &custom_adapter, &shell_metric },
	};

	const additive_clip_format8 additive_formats[] = { additive_clip_format8::none, additive_clip_format8::additive0 };
	for (const additive_clip_format8 additive_format : additive_formats)
	{
		const track_array* base_track_list_ptr = additive_format != additive_clip_format8::none ? &base_track_list : nullptr;

		for (const test_case& case_ : test_cases)
		{
			const track_array_vqvf track_list = make_vqv_clip(allocator, case_.kind);

			compression_settings settings = get_default_compression_settings();
			settings.transform_runtime_type = case_.type;
			settings.custom_transform_adapter = case_.custom_adapter;
			settings.transform_metric = case_.metric;

			compressed_tracks* tracks = compress(allocator, track_list, settings, base_track_list_ptr, additive_format);

			const float error = measure_error(allocator, track_list, *tracks, settings, base_track_list_ptr, additive_format);
			CHECK(error >= 0.0F);
			CHECK(error < 0.01F);

			allocator.deallocate(tracks, tracks->get_size());
		}
	}
}

TEST_CASE("transform runtime compression gives the same result with virtual functions", "[compression][transform]")
{
	ansi_allocator allocator;

	const track_array_vqvf track_list = make_vqv_clip(allocator, scale_kind::non_uniform);
	const track_array_vqvf base_track_list = make_base(allocator);

	// The custom adapters forward to the built-in adapters: the custom transform type uses the same math
	// We cannot use 'custom_vqm_adapter' here: the test code can use FMA contraction, and the result can change by one bit
	forwarding_adapter<vqmf_transform_adapter> custom_vqm;
	forwarding_adapter<vqvf_transform_adapter> custom_vqv;

	// A transform metric that ACL does not own: compression uses its virtual functions
	shell_transform_metric shell_metric;

	struct test_case
	{
		transform_runtime_type_t builtin_type;
		itransform_adapter* custom_adapter;
	};

	// A built-in type with the built-in metric uses code without virtual functions
	// A custom adapter with the same math uses the virtual functions, the result is the same
	const test_case test_cases[] =
	{
		{ transform_runtime_type_t::vqmf, &custom_vqm },
		{ transform_runtime_type_t::vqvf, &custom_vqv },
	};

	const additive_clip_format8 additive_formats[] = { additive_clip_format8::none, additive_clip_format8::additive0 };
	for (const additive_clip_format8 additive_format : additive_formats)
	{
		const track_array* base_track_list_ptr = additive_format != additive_clip_format8::none ? &base_track_list : nullptr;

		for (const test_case& case_ : test_cases)
		{
			compression_settings builtin_settings = get_default_compression_settings();
			builtin_settings.transform_runtime_type = case_.builtin_type;

			compression_settings builtin_virtual_metric_settings = builtin_settings;
			builtin_virtual_metric_settings.transform_metric = &shell_metric;

			compression_settings custom_settings = get_default_compression_settings();
			custom_settings.transform_runtime_type = transform_runtime_type_t::custom;
			custom_settings.custom_transform_adapter = case_.custom_adapter;
			custom_settings.transform_metric = &shell_metric;

			compressed_tracks* builtin_tracks = compress(allocator, track_list, builtin_settings, base_track_list_ptr, additive_format);
			compressed_tracks* builtin_virtual_metric_tracks = compress(allocator, track_list, builtin_virtual_metric_settings, base_track_list_ptr, additive_format);
			compressed_tracks* custom_tracks = compress(allocator, track_list, custom_settings, base_track_list_ptr, additive_format);

#if ACL_TEST_CODE_PATHS_GIVE_SAME_BITS
			CHECK(builtin_virtual_metric_tracks->get_hash() == builtin_tracks->get_hash());
			CHECK(custom_tracks->get_hash() == builtin_tracks->get_hash());
#else
			// The code paths can round other operations, thus we check only that each error is small
			CHECK(measure_error(allocator, track_list, *builtin_tracks, builtin_settings, base_track_list_ptr, additive_format) < 0.01F);
			CHECK(measure_error(allocator, track_list, *builtin_virtual_metric_tracks, builtin_virtual_metric_settings, base_track_list_ptr, additive_format) < 0.01F);
			CHECK(measure_error(allocator, track_list, *custom_tracks, custom_settings, base_track_list_ptr, additive_format) < 0.01F);
#endif

			allocator.deallocate(builtin_tracks, builtin_tracks->get_size());
			allocator.deallocate(builtin_virtual_metric_tracks, builtin_virtual_metric_tracks->get_size());
			allocator.deallocate(custom_tracks, custom_tracks->get_size());
		}
	}
}

TEST_CASE("transform runtime conversion arguments", "[compression][transform]")
{
	ansi_allocator allocator;

	checking_adapter adapter;
	shell_transform_metric shell_metric;

	// Without scale, compression must still use the custom transform adapter
	const scale_kind scale_kinds[] = { scale_kind::none, scale_kind::non_uniform };
	for (const scale_kind kind : scale_kinds)
	{
		adapter.reset_counters();

		// The clip has more than one segment: the sample index must be the index in the clip, not in the segment
		const track_array_vqvf track_list = make_vqv_clip(allocator, kind);

		// Pre-processing converts the samples of the track list that it changes
		{
			track_array_vqvf pre_processed_track_list = make_vqv_clip(allocator, kind);
			adapter.raw_tracks = &pre_processed_track_list;

			pre_process_settings_t pre_process_settings;
			pre_process_settings.actions = pre_process_actions::recommended;
			pre_process_settings.precision_policy = pre_process_precision_policy::lossy;
			pre_process_settings.transform_runtime_type = transform_runtime_type_t::custom;
			pre_process_settings.custom_transform_adapter = &adapter;
			pre_process_settings.transform_metric = &shell_metric;

			CHECK(pre_process_track_list(allocator, pre_process_settings, pre_processed_track_list).empty());
		}

		// Compression and the error measurement convert the samples of the raw track list
		adapter.raw_tracks = &track_list;

		compression_settings settings = get_default_compression_settings();
		settings.transform_runtime_type = transform_runtime_type_t::custom;
		settings.custom_transform_adapter = &adapter;
		settings.transform_metric = &shell_metric;

		compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

		CHECK(adapter.num_invalid_arguments == 0);
		CHECK(adapter.num_raw_mismatches == 0);
		CHECK(adapter.num_raw_conversions != 0);
		CHECK(adapter.num_lossy_conversions != 0);
		CHECK(adapter.max_sample_index == k_num_samples - 1);

		// The error measurement must also use the custom transform adapter
		adapter.reset_counters();

		const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
		CHECK(error < 0.01F);

		allocator.deallocate(tracks, tracks->get_size());

		CHECK(adapter.num_invalid_arguments == 0);
		CHECK(adapter.num_raw_mismatches == 0);
		CHECK(adapter.num_raw_conversions != 0);
		CHECK(adapter.num_lossy_conversions != 0);
		CHECK(adapter.max_sample_index == k_num_samples - 1);
	}
}

TEST_CASE("transform runtime compression with vqsf tracks", "[compression][transform]")
{
	ansi_allocator allocator;

	const track_array_vqsf track_list = make_vqs_clip(allocator);
	const compression_settings settings = get_default_compression_settings();

	// 'automatic' uses VQS with the precise metric
	compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

	const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
	CHECK(error >= 0.0F);
	CHECK(error < 0.01F);

	// The precise metric measures the exact error: it is not below the error of the shell metric
	shell_transform_metric shell_metric;
	compression_settings shell_settings = settings;
	shell_settings.transform_metric = &shell_metric;
	CHECK(error >= measure_error(allocator, track_list, *tracks, shell_settings, nullptr, additive_clip_format8::none) - 1.0E-6F);

	allocator.deallocate(tracks, tracks->get_size());
}

// This test uses the deprecated legacy error metric of the settings
ACL_IMPL_DEPRECATION_WARNING_PUSH

TEST_CASE("transform runtime error with the legacy error metric", "[compression][transform]")
{
	ansi_allocator allocator;

	const track_array_vqvf track_list = make_vqv_clip(allocator, scale_kind::non_uniform);

	vqvf_transform_error_metric legacy_metric;
	compression_settings settings = get_default_compression_settings();
	settings.error_metric = &legacy_metric;

	compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

	decompression_context<debug_transform_decompression_settings> context;
	REQUIRE(context.initialize(*tracks));

	// With the legacy error metric in the settings, we measure with it
	const track_error settings_error = calculate_compression_error(allocator, track_list, context, settings);
	const track_error legacy_error = calculate_compression_error(allocator, track_list, context, legacy_metric);
	CHECK(settings_error.error == legacy_error.error);
	CHECK(settings_error.index == legacy_error.index);

	allocator.deallocate(tracks, tracks->get_size());
}

TEST_CASE("track_array playback scale", "[compression][transform][playback_scale]")
{
	ansi_allocator allocator;

	track_array_vqvf track_list = make_vqv_clip(allocator, scale_kind::none);
	CHECK(track_list.get_playback_scale() == 1.0F);
	CHECK(track_list.is_valid().empty());

	track_list.set_playback_scale(2.5F);
	CHECK(track_list.is_valid().empty());

	// A move keeps the playback scale
	track_array_vqvf moved_track_list(std::move(track_list));
	CHECK(moved_track_list.get_playback_scale() == 2.5F);

	// The playback scale must be positive and finite
	const float invalid_scales[] = { 0.0F, -1.0F, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN() };
	for (const float invalid_scale : invalid_scales)
	{
		moved_track_list.set_playback_scale(invalid_scale);
		CHECK(moved_track_list.is_valid().any());
	}
}

TEST_CASE("the playback scale divides the precision and multiplies the error", "[compression][transform][playback_scale]")
{
	ansi_allocator allocator;

	const track_array_vqvf base_track_list = make_base(allocator);
	vqvf_transform_error_metric legacy_metric;
	vqvf_matrix3x4f_transform_error_metric legacy_matrix_metric;	// Uses the bit rate algorithm v1

	struct test_case
	{
		transform_runtime_type_t type;
		itransform_error_metric* legacy_metric;
		additive_clip_format8 additive_format;
		float keyframe_stripping_threshold;
	};

	const test_case test_cases[] =
	{
		{ transform_runtime_type_t::automatic, nullptr, additive_clip_format8::none, 0.0F },
		{ transform_runtime_type_t::vqvf, nullptr, additive_clip_format8::none, 0.0F },
		{ transform_runtime_type_t::matrix3x4f, nullptr, additive_clip_format8::none, 0.0F },
		{ transform_runtime_type_t::automatic, nullptr, additive_clip_format8::additive1, 0.0F },
		{ transform_runtime_type_t::automatic, nullptr, additive_clip_format8::none, 0.004F },
		{ transform_runtime_type_t::automatic, &legacy_metric, additive_clip_format8::none, 0.0F },
		{ transform_runtime_type_t::automatic, &legacy_matrix_metric, additive_clip_format8::none, 0.004F },
	};

	// With a power of two, the division of the precision and the multiplication of the error are exact
	const float playback_scales[] = { 4.0F, 0.5F };

	for (const test_case& case_ : test_cases)
	{
		const track_array* base_track_list_ptr = case_.additive_format != additive_clip_format8::none ? &base_track_list : nullptr;

		for (const float playback_scale : playback_scales)
		{
			// The clip at playback: the precision and the threshold are in playback units
			track_array_vqvf scaled_track_list = make_vqv_clip(allocator, scale_kind::non_uniform);
			scaled_track_list.set_playback_scale(playback_scale);

			// The same clip without a playback scale: the precision and the threshold are in the units of the clip
			track_array_vqvf track_list = make_vqv_clip(allocator, scale_kind::non_uniform);
			for (track& track_ : track_list)
				track_.get_description<track_desc_transformf>().precision = k_precision / playback_scale;

			compression_settings scaled_settings = get_default_compression_settings();
			scaled_settings.transform_runtime_type = case_.type;
			scaled_settings.error_metric = case_.legacy_metric;
			scaled_settings.keyframe_stripping.threshold = case_.keyframe_stripping_threshold;

			compression_settings settings = scaled_settings;
			settings.keyframe_stripping.threshold = case_.keyframe_stripping_threshold / playback_scale;

			compressed_tracks* scaled_tracks = compress(allocator, scaled_track_list, scaled_settings, base_track_list_ptr, case_.additive_format);
			compressed_tracks* tracks = compress(allocator, track_list, settings, base_track_list_ptr, case_.additive_format);

			// Compression makes the same decisions
			CHECK(scaled_tracks->get_size() == tracks->get_size());
			CHECK(scaled_tracks->get_hash() == tracks->get_hash());

			// The error at playback is the error in the units of the clip multiplied by the playback scale
			const float scaled_error = measure_error(allocator, scaled_track_list, *scaled_tracks, scaled_settings, base_track_list_ptr, case_.additive_format);
			const float error = measure_error(allocator, track_list, *tracks, settings, base_track_list_ptr, case_.additive_format);
			CHECK(scaled_error == error * playback_scale);

			allocator.deallocate(scaled_tracks, scaled_tracks->get_size());
			allocator.deallocate(tracks, tracks->get_size());
		}
	}
}

TEST_CASE("the error between two raw track arrays uses the playback scale", "[compression][transform][playback_scale]")
{
	ansi_allocator allocator;

	track_array_vqvf track_list0 = make_vqv_clip(allocator, scale_kind::non_uniform);
	track_array_vqvf track_list1 = make_vqv_clip(allocator, scale_kind::non_uniform);

	// Move one sample a little
	track_vqvf& track1 = track_list1[k_num_transforms - 1];
	track1[k_num_samples / 2].translation = rtm::vector_add(track1[k_num_samples / 2].translation, rtm::vector_set(0.01F, 0.0F, 0.0F));

	const compression_settings settings = get_default_compression_settings();
	const track_error error = calculate_compression_error(allocator, track_list0, track_list1, settings);
	CHECK(error.error > 0.0F);

	track_list0.set_playback_scale(2.0F);
	track_list1.set_playback_scale(2.0F);
	const track_error scaled_error = calculate_compression_error(allocator, track_list0, track_list1, settings);
	CHECK(scaled_error.error == error.error * 2.0F);
	CHECK(scaled_error.index == error.index);

	// Both track arrays must have the same playback scale
	track_list1.set_playback_scale(1.0F);
	CHECK_THROWS(calculate_compression_error(allocator, track_list0, track_list1, settings));
}

TEST_CASE("the constant translation test uses the scale of the parent", "[compression][transform]")
{
	ansi_allocator allocator;

	// A chain of three transforms. The root has a large constant scale, for example from a conversion of units.
	// The translation of the child moves by less than the precision in local space, and by much more in object space.
	const float root_scale = 100.0F;
	const float translation_delta = 0.004F;
	const float precision = 0.01F;

	const uint32_t num_transforms = 3;
	track_array_vqvf track_list(allocator, num_transforms);
	for (uint32_t transform_index = 0; transform_index < num_transforms; ++transform_index)
	{
		track_desc_transformf desc;
		desc.output_index = transform_index;
		desc.parent_index = transform_index == 0 ? k_invalid_track_index : (transform_index - 1);
		desc.precision = precision;
		desc.shell_distance = 3.0F;

		track_vqvf track = track_vqvf::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
		for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
		{
			const float alpha = float(sample_index) / float(k_num_samples - 1);

			rtm::vqvf transform = rtm::vqv_identity();
			if (transform_index == 0)
				transform.scale = rtm::vector_set(root_scale);
			else if (transform_index == 1)
				transform.translation = rtm::vector_set(10.0F + translation_delta * std::sin(alpha * 6.0F), 0.0F, 0.0F);
			else
				transform.translation = rtm::vector_set(0.0F, 10.0F, 0.0F);

			track[sample_index] = transform;
		}

		track_list[transform_index] = std::move(track);
	}

	const compression_settings settings = get_default_compression_settings();
	compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

	// Before the fix, the translation of the child was constant and the error was about 'root_scale * translation_delta'
	const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
	CHECK(error <= precision);

	allocator.deallocate(tracks, tracks->get_size());
}

namespace
{
	// A transform of a small clip for the tests of the constant sub-track test
	struct constant_test_transform
	{
		uint32_t parent_index;
		float precision;
		float shell_distance;
		rtm::vqvf transform;
		float noise_angle;		// The amplitude of a rotation noise around Z, in radians
	};

	track_array_vqvf make_constant_test_clip(iallocator& allocator, const constant_test_transform* transforms, uint32_t num_transforms)
	{
		track_array_vqvf track_list(allocator, num_transforms);
		for (uint32_t transform_index = 0; transform_index < num_transforms; ++transform_index)
		{
			const constant_test_transform& transform = transforms[transform_index];

			track_desc_transformf desc;
			desc.output_index = transform_index;
			desc.parent_index = transform.parent_index;
			desc.precision = transform.precision;
			desc.shell_distance = transform.shell_distance;

			track_vqvf track = track_vqvf::make_reserve(desc, allocator, k_num_samples, k_sample_rate);
			for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
			{
				const float alpha = float(sample_index) / float(k_num_samples - 1);
				const rtm::quatf noise = rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), transform.noise_angle * std::sin(alpha * 9.0F));

				rtm::vqvf sample = transform.transform;
				sample.rotation = rtm::quat_normalize(rtm::quat_mul(sample.rotation, noise));
				track[sample_index] = sample;
			}

			track_list[transform_index] = std::move(track);
		}

		return track_list;
	}

	// Decompresses each sample of the first 'num_transforms' tracks
	track_array_vqvf decompress_constant_test_clip(iallocator& allocator, const compressed_tracks& tracks, const track_array_vqvf& raw_track_list, uint32_t num_transforms)
	{
		decompression_context<debug_transform_decompression_settings> context;
		REQUIRE(context.initialize(tracks));

		acl_impl::debug_track_writer writer(allocator, track_type8::vqvf, raw_track_list.get_num_tracks());

		track_array_vqvf track_list(allocator, num_transforms);
		for (uint32_t transform_index = 0; transform_index < num_transforms; ++transform_index)
			track_list[transform_index] = track_vqvf::make_reserve(raw_track_list[transform_index].get_description(), allocator, k_num_samples, k_sample_rate);

		for (uint32_t sample_index = 0; sample_index < k_num_samples; ++sample_index)
		{
			writer.initialize_with_defaults(raw_track_list);
			context.seek(double(sample_index) / k_sample_rate, sample_rounding_policy::nearest);
			context.decompress_tracks(writer);

			for (uint32_t transform_index = 0; transform_index < num_transforms; ++transform_index)
				track_list[transform_index][sample_index] = writer.read_vqv(transform_index);
		}

		return track_list;
	}

	// Copies the first 'num_transforms' tracks
	track_array_vqvf copy_constant_test_clip(iallocator& allocator, const track_array_vqvf& track_list, uint32_t num_transforms)
	{
		track_array_vqvf result(allocator, num_transforms);
		for (uint32_t transform_index = 0; transform_index < num_transforms; ++transform_index)
		{
			const track_vqvf& track = track_list[transform_index];
			result[transform_index] = track_vqvf::make_copy(track.get_description(), allocator, &track[0], track.get_num_samples(), track.get_sample_rate());
		}

		return result;
	}
}

TEST_CASE("the constant rotation test uses the scale of the transform one time", "[compression][transform]")
{
	ansi_allocator allocator;

	// The rotation of the transform with a small scale moves by 3x the precision on the child shell.
	// Before the fix, the scale of the transform applied two times and the rotation was constant.
	const float precision = 0.01F;
	const uint32_t none = k_invalid_track_index;

	for (const float scale : { 0.01F, 0.1F, 1.0F, 2.0F })
	{
		INFO("scale: " << scale);

		const float noise_angle = (3.0F * precision) / (13.0F * scale);
		const constant_test_transform transforms[] =
		{
			{ none, precision, 3.0F, rtm::vqv_identity(), 0.0F },
			{ 0, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(scale)), noise_angle },
			{ 1, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0F, 10.0F, 0.0F), rtm::vector_set(1.0F)), 0.0F },
		};

		const track_array_vqvf track_list = make_constant_test_clip(allocator, transforms, 3);

		const compression_settings settings = get_default_compression_settings();
		compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

		const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
		CHECK(error <= precision);

		allocator.deallocate(tracks, tracks->get_size());
	}
}

TEST_CASE("the constant test uses the smallest precision of the descendants", "[compression][transform]")
{
	ansi_allocator allocator;

	// Two children of the transform with the noise: a near child with a small precision and a far child.
	// The far child is dominant. Before the fix, its precision applied to the near child.
	// The transform with the noise has a small shell: the error of the first three tracks is the error of the near child.
	const float near_precision = 0.001F;
	const float far_precision = 0.01F;
	const float noise_angle = (0.8F * far_precision) / 23.0F;
	const uint32_t none = k_invalid_track_index;

	const constant_test_transform transforms[] =
	{
		{ none, far_precision, 0.001F, rtm::vqv_identity(), 0.0F },
		{ 0, far_precision, 0.001F, rtm::vqv_identity(), noise_angle },
		{ 1, near_precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(1.0F, 0.0F, 0.0F), rtm::vector_set(1.0F)), 0.0F },
		{ 1, far_precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(20.0F, 0.0F, 0.0F), rtm::vector_set(1.0F)), 0.0F },
	};

	const track_array_vqvf track_list = make_constant_test_clip(allocator, transforms, 4);

	const compression_settings settings = get_default_compression_settings();
	compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

	const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
	CHECK(error <= far_precision);

	// Without the far child
	const track_array_vqvf raw_near_track_list = copy_constant_test_clip(allocator, track_list, 3);
	const track_array_vqvf lossy_near_track_list = decompress_constant_test_clip(allocator, *tracks, track_list, 3);
	const track_error near_error = calculate_compression_error(allocator, raw_near_track_list, lossy_near_track_list, settings);
	CHECK(near_error.error <= near_precision);

	allocator.deallocate(tracks, tracks->get_size());
}

TEST_CASE("the constant test bounds a non-uniform scale with a rotation", "[compression][transform]")
{
	ansi_allocator allocator;

	// A rotation between two non-uniform scales: the true stretch is 10x the product of the scales per component.
	// Before the fix, the shell used the product per component and the root rotation was constant.
	const float precision = 0.01F;
	const float noise_angle = (5.0F * precision) / 400.0F;
	const rtm::quatf rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), rtm::constants::half_pi());
	const uint32_t none = k_invalid_track_index;

	const constant_test_transform transforms[] =
	{
		{ none, precision, 3.0F, rtm::vqv_identity(), noise_angle },
		{ 0, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0F, 10.0F, 1.0F)), 0.0F },
		{ 1, precision, 3.0F, rtm::vqv_set(rotation, rtm::vector_zero(), rtm::vector_set(10.0F, 1.0F, 1.0F)), 0.0F },
		{ 2, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(1.0F, 0.0F, 0.0F), rtm::vector_set(1.0F)), 0.0F },
	};

	const track_array_vqvf track_list = make_constant_test_clip(allocator, transforms, 4);

	const transform_runtime_type_t types[] = { transform_runtime_type_t::automatic, transform_runtime_type_t::matrix3x4f };
	for (const transform_runtime_type_t type : types)
	{
		compression_settings settings = get_default_compression_settings();
		settings.transform_runtime_type = type;

		compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

		const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
		CHECK(error <= precision);

		allocator.deallocate(tracks, tracks->get_size());
	}
}

TEST_CASE("the bit rate search uses the raw value of a stripped track", "[compression][transform]")
{
	ansi_allocator allocator;

	// The root is stripped and has a constant rotation with W near 0. Its children are far from it.
	// The compressed rotation rebuilds W from [xyz]: W becomes about 2.0E-4 and the error on the children is about 0.1.
	// The runtime does not decompress a stripped track, and calculate_compression_error uses its raw value.
	// Before the fix, the bit rate search used the rebuilt W: it measured an error that no bit rate removes,
	// and it selected higher bit rates: the compressed size was 88% larger than with an identity root.
	// With the raw value, the rotation of the root does not change the bit rates of its children.
	const float precision = 0.01F;
	const float noise_angle = 0.05F;
	const uint32_t none = k_invalid_track_index;

	const rtm::quatf root_rotations[] =
	{
		rtm::quat_identity(),
		rtm::quat_set(-4.3E-17F, 0.7071068F, -0.7071068F, 4.3E-17F),
	};

	uint32_t compressed_sizes[2] = { 0, 0 };
	for (uint32_t rotation_index = 0; rotation_index < 2; ++rotation_index)
	{
		INFO("root rotation: " << rotation_index);

		const constant_test_transform transforms[] =
		{
			{ none, precision, 3.0F, rtm::vqv_set(root_rotations[rotation_index], rtm::vector_zero(), rtm::vector_set(1.0F)), 0.0F },
			{ 0, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0F, 250.0F, 0.0F), rtm::vector_set(1.0F)), noise_angle },
			{ 1, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0F, 30.0F, 0.0F), rtm::vector_set(1.0F)), noise_angle },
			{ 2, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0F, 40.0F, 0.0F), rtm::vector_set(1.0F)), noise_angle },
		};

		track_array_vqvf track_list = make_constant_test_clip(allocator, transforms, 4);

		// Strip the root
		track_list[0].get_description().output_index = k_invalid_track_index;
		for (uint32_t transform_index = 1; transform_index < 4; ++transform_index)
			track_list[transform_index].get_description().output_index = transform_index - 1;

		const compression_settings settings = get_default_compression_settings();
		compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

		const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
		CHECK(error <= precision);

		compressed_sizes[rotation_index] = tracks->get_size();

		allocator.deallocate(tracks, tracks->get_size());
	}

	// The float rounding of the object space transforms can change a bit rate
	CHECK(float(compressed_sizes[1]) <= float(compressed_sizes[0]) * 1.05F);
}

TEST_CASE("the bit rate search skips animated stripped tracks and keeps their raw transforms in ancestor chains", "[compression][transform]")
{
	ansi_allocator allocator;

	const float precision = 0.01F;
	const float noise_angle = 0.05F;
	const uint32_t none = k_invalid_track_index;

	// Track 0 is an animated stripped root. Its raw transform still combines with tracks 1 and 2.
	// Track 3 is an animated stripped leaf far from track 2. It must stay in the critical set of its ancestors.
	const constant_test_transform transforms[] =
	{
		{ none, precision, 3.0F, rtm::vqv_set(rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 1.0F, 0.0F), 0.5F), rtm::vector_set(10.0F, 20.0F, 30.0F), rtm::vector_set(1.0F)), noise_angle },
		{ 0, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0F, 50.0F, 0.0F), rtm::vector_set(1.0F)), noise_angle },
		{ 1, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0F, 30.0F, 0.0F), rtm::vector_set(1.0F)), noise_angle },
		{ 2, precision, 3.0F, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0F, 200.0F, 0.0F), rtm::vector_set(1.0F)), noise_angle },
	};

	track_array_vqvf track_list = make_constant_test_clip(allocator, transforms, 4);
	track_list[0].get_description().output_index = k_invalid_track_index;
	track_list[1].get_description().output_index = 0;
	track_list[2].get_description().output_index = 1;
	track_list[3].get_description().output_index = k_invalid_track_index;

	const compression_settings settings = get_default_compression_settings();
	compressed_tracks* tracks = compress(allocator, track_list, settings, nullptr, additive_clip_format8::none);

	const float error = measure_error(allocator, track_list, *tracks, settings, nullptr, additive_clip_format8::none);
	CHECK(error <= precision);

	allocator.deallocate(tracks, tracks->get_size());
}

TEST_CASE("small and zero scales do not hide errors between frames or during cross-blends", "[compression][transform]")
{
	ansi_allocator allocator;

	const float precision = 0.01F;
	const float shell_distance = 3.0F;

	// Measures the max object space error over integer frames and midpoints (s + 0.5).
	// When 'override_parent_scale' > 0.0, replaces the parent scale during object space evaluation
	// to simulate a cross-blend with a clip where the prop is visible.
	auto measure_midpoint_error = [&](const track_array_vqvf& raw_tracks, const compressed_tracks& compressed, float override_parent_scale)
	{
		decompression_context<default_transform_decompression_settings> ctx;
		REQUIRE(ctx.initialize(compressed));

		const uint32_t num_tracks = raw_tracks.get_num_tracks();
		const uint32_t num_samples = raw_tracks.get_num_samples_per_track();
		const double sample_rate = raw_tracks.get_sample_rate();

		acl_impl::debug_track_writer lossy_writer(allocator, track_type8::vqvf, num_tracks);
		rtm::vqvf* raw_local = allocate_type_array<rtm::vqvf>(allocator, num_tracks);
		rtm::vqvf* raw_obj = allocate_type_array<rtm::vqvf>(allocator, num_tracks);
		rtm::vqvf* lossy_obj = allocate_type_array<rtm::vqvf>(allocator, num_tracks);

		float worst = 0.0F;
		const uint32_t num_steps = (num_samples * 2) - 1;
		for (uint32_t step = 0; step < num_steps; ++step)
		{
			const uint32_t idx0 = step / 2;
			const uint32_t idx1 = (step % 2 == 0 || idx0 + 1 >= num_samples) ? idx0 : (idx0 + 1);
			const float alpha = (step % 2 == 0) ? 0.0F : 0.5F;
			const double sample_time = (double(idx0) + double(alpha)) / sample_rate;

			for (uint32_t i = 0; i < num_tracks; ++i)
			{
				const rtm::vqvf& s0 = raw_tracks[i][idx0];
				const rtm::vqvf& s1 = raw_tracks[i][idx1];
				raw_local[i].rotation = rtm::quat_lerp(s0.rotation, s1.rotation, alpha);
				raw_local[i].translation = rtm::vector_lerp(s0.translation, s1.translation, alpha);
				raw_local[i].scale = rtm::vector_lerp(s0.scale, s1.scale, alpha);
			}

			lossy_writer.initialize_with_defaults(raw_tracks);
			ctx.seek(sample_time, sample_rounding_policy::none);
			ctx.decompress_tracks(lossy_writer);

			rtm::vqvf* lossy_local = lossy_writer.get_vqvf_tracks();
			if (override_parent_scale > 0.0F)
			{
				const rtm::vector4f scale_override = rtm::vector_set(override_parent_scale);
				raw_local[0].scale = scale_override;
				lossy_local[0].scale = scale_override;
			}

			for (uint32_t i = 0; i < num_tracks; ++i)
			{
				const uint32_t parent = raw_tracks[i].get_description().parent_index;
				if (parent == k_invalid_track_index)
				{
					raw_obj[i] = raw_local[i];
					lossy_obj[i] = lossy_local[i];
				}
				else
				{
					raw_obj[i] = rtm::vqv_mul(raw_local[i], raw_obj[parent]);
					lossy_obj[i] = rtm::vqv_mul(lossy_local[i], lossy_obj[parent]);
				}
			}

			for (uint32_t i = 0; i < num_tracks; ++i)
			{
				const float d = raw_tracks[i].get_description().shell_distance;
				const rtm::vector4f pts[3] = {
					rtm::vector_set(d, 0.0F, 0.0F),
					rtm::vector_set(0.0F, d, 0.0F),
					rtm::vector_set(0.0F, 0.0F, d),
				};
				for (const rtm::vector4f& pt : pts)
				{
					const rtm::vector4f p0 = rtm::vqv_mul_point3(pt, raw_obj[i]);
					const rtm::vector4f p1 = rtm::vqv_mul_point3(pt, lossy_obj[i]);
					worst = rtm::scalar_max(worst, rtm::vector_distance3(p0, p1));
				}
			}
		}

		deallocate_type_array(allocator, raw_local, num_tracks);
		deallocate_type_array(allocator, raw_obj, num_tracks);
		deallocate_type_array(allocator, lossy_obj, num_tracks);
		return worst;
	};

	auto make_prop_clip = [&](uint32_t num_samples)
	{
		track_array_vqvf tracks(allocator, 2);

		track_desc_transformf parent_desc;
		parent_desc.output_index = 0;
		parent_desc.parent_index = k_invalid_track_index;
		parent_desc.precision = precision;
		parent_desc.shell_distance = shell_distance;
		tracks[0] = track_vqvf::make_reserve(parent_desc, allocator, num_samples, k_sample_rate);

		track_desc_transformf child_desc;
		child_desc.output_index = 1;
		child_desc.parent_index = 0;
		child_desc.precision = precision;
		child_desc.shell_distance = shell_distance;
		tracks[1] = track_vqvf::make_reserve(child_desc, allocator, num_samples, k_sample_rate);

		return tracks;
	};

	const transform_runtime_type_t runtime_types[] = { transform_runtime_type_t::automatic, transform_runtime_type_t::matrix3x4f };

	// Case 1: Visible at frames 0..7 (child at 5.0), hidden at frames 8..15 (scale 0.0, child at 125.0).
	// Tests compact_constant_streams without pre-process.
	{
		track_array_vqvf tracks = make_prop_clip(16);
		for (uint32_t s = 0; s < 16; ++s)
		{
			const bool hidden = s >= 8;
			tracks[0][s] = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(hidden ? 0.0F : 1.0F));
			tracks[1][s] = rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(hidden ? 125.0F : 5.0F, 0.0F, 0.0F), rtm::vector_set(1.0F));
		}

		for (const transform_runtime_type_t type : runtime_types)
		{
			compression_settings settings = get_default_compression_settings();
			settings.transform_runtime_type = type;

			compressed_tracks* compressed = compress(allocator, tracks, settings, nullptr, additive_clip_format8::none);
			CHECK(measure_midpoint_error(tracks, *compressed, 0.0F) <= precision);
			allocator.deallocate(compressed, compressed->get_size());
		}
	}

	// Case 2: Two segments: segment 0 (0..15) is hidden (scale 0.0 or 1e-4, child moves 0..120),
	// segment 1 (16..31) is visible (scale 1.0, child moves 0..10).
	// Tests quantization bit rate search (prevents bit rate 0 on segment 0).
	for (const float hidden_scale : { 0.0F, 1.0E-4F })
	{
		track_array_vqvf tracks = make_prop_clip(32);
		for (uint32_t s = 0; s < 32; ++s)
		{
			const bool hidden = s < 16;
			tracks[0][s] = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(hidden ? hidden_scale : 1.0F));
			const float x = hidden ? (float(s) / 15.0F) * 120.0F : (float(s - 16) / 15.0F) * 10.0F;
			tracks[1][s] = rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, 0.0F, 0.0F), rtm::vector_set(1.0F));
		}

		for (const transform_runtime_type_t type : runtime_types)
		{
			compression_settings settings = get_default_compression_settings();
			settings.transform_runtime_type = type;

			compressed_tracks* compressed = compress(allocator, tracks, settings, nullptr, additive_clip_format8::none);
			CHECK(measure_midpoint_error(tracks, *compressed, 0.0F) <= precision);
			allocator.deallocate(compressed, compressed->get_size());
		}
	}

	// Case 3: Permanently hidden prop (scale 1e-4 on all 32 frames, child moves non-linearly).
	// Tests cross-blend safety with parent scale overridden to 1.0, and tests keyframe stripping.
	{
		track_array_vqvf tracks = make_prop_clip(32);
		for (uint32_t s = 0; s < 32; ++s)
		{
			tracks[0][s] = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0E-4F));
			const float angle = float(s) * 0.25F;
			tracks[1][s] = rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(50.0F * std::sin(angle), 0.0F, 0.0F), rtm::vector_set(1.0F));
		}

		compression_settings settings = get_default_compression_settings();
		settings.keyframe_stripping.threshold = precision;

		compressed_tracks* compressed = compress(allocator, tracks, settings, nullptr, additive_clip_format8::none);
		CHECK(measure_midpoint_error(tracks, *compressed, 1.0F) <= precision);
		allocator.deallocate(compressed, compressed->get_size());
	}

	// Case 4: Own scale transitions from 0.0 (frames 0..7, rotated) to 1.0 (frames 8..15, identity).
	// Tests own scale clamping during rotation quantization and compaction.
	{
		track_array_vqvf tracks = make_prop_clip(16);
		const rtm::quatf rot = rtm::quat_from_axis_angle(rtm::vector_set(0.0F, 0.0F, 1.0F), 1.0F);
		for (uint32_t s = 0; s < 16; ++s)
		{
			const bool hidden = s < 8;
			tracks[0][s] = rtm::vqv_set(hidden ? rot : rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(hidden ? 0.0F : 1.0F));
			tracks[1][s] = rtm::vqv_identity();
		}

		compression_settings settings = get_default_compression_settings();
		compressed_tracks* compressed = compress(allocator, tracks, settings, nullptr, additive_clip_format8::none);
		CHECK(measure_midpoint_error(tracks, *compressed, 0.0F) <= precision);
		allocator.deallocate(compressed, compressed->get_size());
	}
}

ACL_IMPL_DEPRECATION_WARNING_POP

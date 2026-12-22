#pragma once

////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2023 Nicholas Frechette & Animation Compression Library contributors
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

#include "acl/version.h"
#include "acl/core/impl/compiler_utils.h"
#include "acl/compression/impl/optimize_looping.transform.h"
#include "acl/compression/impl/pre_process.common.h"
#include "acl/compression/impl/transform_clip_adapters.h"
#include "acl/compression/impl/transform_track_utils.h"
#include "acl/math/quatf.h"

#include <rtm/quatf.h>
#include <rtm/vqf.h>
#include <rtm/vqsf.h>
#include <rtm/vqvf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

ACL_IMPL_FILE_PRAGMA_PUSH

// This file reads the deprecated error metric of the settings
ACL_IMPL_DEPRECATION_WARNING_PUSH

namespace acl
{
	ACL_IMPL_VERSION_NAMESPACE_BEGIN

	namespace acl_impl
	{
		// Sets the scale of a transform sample, a VQ sample has no scale
		// A VQS sample has a uniform scale: we use the X component, its value is in [w]
		inline void RTM_SIMD_CALL pre_process_set_sample_scale(rtm::vqvf& sample, rtm::vector4f_arg0 scale) { sample.scale = scale; }
		inline void RTM_SIMD_CALL pre_process_set_sample_scale(const rtm::vqf& sample, rtm::vector4f_arg0 scale) { (void)sample; (void)scale; }
		inline void RTM_SIMD_CALL pre_process_set_sample_scale(rtm::vqsf& sample, rtm::vector4f_arg0 scale) { sample.translation_scale = rtm::vector_set_w(sample.translation_scale, rtm::vector_get_x(scale)); }

		// Returns the translation of a transform sample, a VQS sample has its scale in [w]
		inline rtm::vector4f RTM_SIMD_CALL pre_process_get_sample_translation(const rtm::vqvf& sample) { return sample.translation; }
		inline rtm::vector4f RTM_SIMD_CALL pre_process_get_sample_translation(const rtm::vqf& sample) { return sample.translation; }
		inline rtm::vector4f RTM_SIMD_CALL pre_process_get_sample_translation(const rtm::vqsf& sample) { return sample.translation_scale; }

		// Sets the translation of a transform sample, a VQS sample keeps its scale in [w]
		inline void RTM_SIMD_CALL pre_process_set_sample_translation(rtm::vqvf& sample, rtm::vector4f_arg0 translation) { sample.translation = translation; }
		inline void RTM_SIMD_CALL pre_process_set_sample_translation(rtm::vqf& sample, rtm::vector4f_arg0 translation) { sample.translation = translation; }
		inline void RTM_SIMD_CALL pre_process_set_sample_translation(rtm::vqsf& sample, rtm::vector4f_arg0 translation) { sample.translation_scale = rtm::vector_set_w(translation, rtm::vector_get_w(sample.translation_scale)); }

		//////////////////////////////////////////////////////////////////////////
		// Returns the uniform value of a 3D scale.
		// When the scale is exactly uniform, it is the X component. Otherwise, it is the mean of [xyz].
		inline float RTM_SIMD_CALL pre_process_get_uniform_scale(rtm::vector4f_arg0 scale)
		{
			const float x = rtm::vector_get_x(scale);
			const float y = rtm::vector_get_y(scale);
			const float z = rtm::vector_get_z(scale);
			if (x == y && x == z)
				return x;

			return (x + y + z) * (1.0F / 3.0F);
		}

		// Returns true if a 3D scale is exactly uniform: [xyz] are equal
		inline bool RTM_SIMD_CALL pre_process_is_scale_uniform(rtm::vector4f_arg0 scale)
		{
			return rtm::vector_get_x(scale) == rtm::vector_get_y(scale) && rtm::vector_get_x(scale) == rtm::vector_get_z(scale);
		}

		// Converts a VQV transform into a transform sample
		// A VQS sample uses the uniform value of the scale, see 'pre_process_get_uniform_scale'
		inline void RTM_SIMD_CALL pre_process_set_sample(const rtm::vqvf& transform, rtm::vqvf& out_sample) { out_sample = transform; }
		inline void RTM_SIMD_CALL pre_process_set_sample(const rtm::vqvf& transform, rtm::vqf& out_sample) { out_sample = rtm::vq_set(transform.rotation, transform.translation); }
		inline void RTM_SIMD_CALL pre_process_set_sample(const rtm::vqvf& transform, rtm::vqsf& out_sample) { out_sample = rtm::vqs_set(transform.rotation, transform.translation, pre_process_get_uniform_scale(transform.scale)); }

		template<class track_array_type>
		inline void pre_process_normalize_rotations_impl(track_array_type& track_list)
		{
			const uint32_t num_samples_per_track = track_list.get_num_samples_per_track();

			for (typename track_array_type::track_member_type& track_ : track_list)
			{
				for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
				{
					typename track_array_type::track_member_type::sample_type& sample = track_[sample_index];

					if (!rtm::quat_is_normalized(sample.rotation))
						sample.rotation = quat_normalize_stable(sample.rotation);
				}
			}
		}

		inline void pre_process_normalize_rotations(pre_process_context_t& context)
		{
			if (context.settings.precision_policy == pre_process_precision_policy::lossless)
				return;	// This pre-process action is lossy, do nothing

			if (context.track_list.get_track_type() == track_type8::vqf)
				pre_process_normalize_rotations_impl(track_array_cast<track_array_vqf>(context.track_list));
			else if (context.track_list.get_track_type() == track_type8::vqsf)
				pre_process_normalize_rotations_impl(track_array_cast<track_array_vqsf>(context.track_list));
			else
				pre_process_normalize_rotations_impl(track_array_cast<track_array_vqvf>(context.track_list));
		}

		// Returns the rotation with its [xyz] components set to 0.0 when its W component is exactly 1.0 or -1.0
		// Otherwise, returns the rotation unchanged
		// The sign of W does not change
		inline rtm::quatf RTM_SIMD_CALL pre_process_sanitize_identity_rotation(rtm::quatf_arg0 rotation)
		{
			const float w = rtm::quat_get_w(rotation);
			if (w != 1.0F && w != -1.0F)
				return rotation;

			return rtm::quat_set(0.0F, 0.0F, 0.0F, w);
		}

		// Replaces the rotation of a transform with its sanitized value, see 'pre_process_sanitize_identity_rotation'
		struct pre_process_identity_rotation_fn
		{
			rtm::vqvf RTM_SIMD_CALL operator()(const rtm::vqvf& raw_transform) const
			{
				rtm::vqvf lossy_transform = raw_transform;	// Copy the raw transform
				lossy_transform.rotation = pre_process_sanitize_identity_rotation(raw_transform.rotation);
				return lossy_transform;
			}
		};

		template<class track_array_type>
		inline void pre_process_ensure_quat_w_positive_impl(track_array_type& track_list)
		{
			const uint32_t num_samples_per_track = track_list.get_num_samples_per_track();

			for (typename track_array_type::track_member_type& track_ : track_list)
			{
				for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
				{
					typename track_array_type::track_member_type::sample_type& sample = track_[sample_index];
					sample.rotation = rtm::quat_ensure_positive_w(sample.rotation);
				}
			}
		}

		inline void pre_process_ensure_quat_w_positive(pre_process_context_t& context)
		{
			if (context.track_list.get_track_type() == track_type8::vqf)
				pre_process_ensure_quat_w_positive_impl(track_array_cast<track_array_vqf>(context.track_list));
			else if (context.track_list.get_track_type() == track_type8::vqsf)
				pre_process_ensure_quat_w_positive_impl(track_array_cast<track_array_vqsf>(context.track_list));
			else
				pre_process_ensure_quat_w_positive_impl(track_array_cast<track_array_vqvf>(context.track_list));
		}

		template<class track_array_type>
		inline void pre_process_copy_first_sample_to_last(track_array_type& track_list)
		{
			const uint32_t last_sample_index = track_list.get_num_samples_per_track() - 1;

			for (typename track_array_type::track_member_type& track_ : track_list)
				track_[last_sample_index] = track_[0];
		}

		inline void pre_process_optimize_looping_transform(pre_process_context_t& context)
		{
			track_array& track_list = context.track_list;

			transform_track_array_adapter_t clip_adapter(&track_list, context.settings.transform_base.format, get_base_default_scale(context.settings.transform_base));

			const bool is_looping = is_clip_looping(
				context.allocator,
				clip_adapter,
				context.get_space_context(),
				*context.settings.error_metric,
				context.get_shell_metadata());

			if (is_looping)
			{
				// We just replace the last sample with a copy of the first to ensure that
				// we have perfect looping. We do not change the wrapping mode of the track list.
				if (track_list.get_track_type() == track_type8::vqf)
					pre_process_copy_first_sample_to_last(track_array_cast<track_array_vqf>(track_list));
				else if (track_list.get_track_type() == track_type8::vqsf)
					pre_process_copy_first_sample_to_last(track_array_cast<track_array_vqsf>(track_list));
				else
					pre_process_copy_first_sample_to_last(track_array_cast<track_array_vqvf>(track_list));
			}
		}

		// Replaces a sub-track of a transform with a reference value
		struct pre_process_constant_sub_track_fn
		{
			rtm::vector4f reference;
			animation_track_type8 sub_track_type;

			rtm::vqvf RTM_SIMD_CALL operator()(const rtm::vqvf& raw_transform) const
			{
				rtm::vqvf lossy_transform = raw_transform;	// Copy the raw transform

				switch (sub_track_type)
				{
				case animation_track_type8::rotation:
				default:
					lossy_transform.rotation = rtm::vector_to_quat(reference);
					break;
				case animation_track_type8::translation:
					lossy_transform.translation = reference;
					break;
				case animation_track_type8::scale:
					lossy_transform.scale = reference;
					break;
				}

				return lossy_transform;
			}
		};

		// Replaces the scale of a transform with its uniform value, see 'pre_process_get_uniform_scale'
		struct pre_process_uniform_scale_fn
		{
			rtm::vqvf RTM_SIMD_CALL operator()(const rtm::vqvf& raw_transform) const
			{
				rtm::vqvf lossy_transform = raw_transform;	// Copy the raw transform
				lossy_transform.scale = rtm::vector_set(pre_process_get_uniform_scale(raw_transform.scale));
				return lossy_transform;
			}
		};

		// The buffers of the lossy pre-process test, and the object space transform of the parent of
		// the track that we test, at each sample, in the type of the error metric.
		// The tests of the sub-tracks of a track use the same parent transforms: we compute them one time.
		// The allocations happen on the first test so actions that change nothing do not allocate.
		class pre_process_lossy_test_context_t
		{
		public:
			explicit pre_process_lossy_test_context_t(pre_process_context_t& context)
				: m_context(context)
				, m_allocator(context.allocator)
				, m_track_list(context.track_list)
				, m_error_metric(*context.settings.error_metric)
				, m_num_transforms(context.track_list.get_num_tracks())
				, m_num_samples(context.track_list.get_num_samples_per_track())
				// The error metric calls below always use the variants with scale.
				// The transform layout must agree with them, even when the clip has no scale.
				// For example, the matrix error metric uses a vqvf without scale and a matrix3x4f with scale.
				, m_needs_conversion(context.settings.error_metric->needs_conversion(true))
				, m_transform_size(context.settings.error_metric->get_transform_size(true))
				// A VQ track has no scale, each of its samples uses this scale
				, m_vq_scale(get_base_default_scale(context.settings.transform_base))
			{
			}

			~pre_process_lossy_test_context_t()
			{
				deallocate_type_array(m_allocator, m_chain_indices, m_num_transforms);
				deallocate_type_array(m_allocator, m_parent_indices, m_num_transforms);
				deallocate_type_array(m_allocator, m_local_pose, m_num_transforms);
				deallocate_type_array(m_allocator, m_local_pose_converted, m_transform_size * m_num_transforms);
				deallocate_type_array(m_allocator, m_object_pose, m_transform_size * m_num_transforms);
				deallocate_type_array(m_allocator, m_raw_object_transform, m_transform_size);
				deallocate_type_array(m_allocator, m_parent_object_transforms, m_transform_size * m_num_samples);
			}

			pre_process_lossy_test_context_t(const pre_process_lossy_test_context_t&) = delete;
			pre_process_lossy_test_context_t& operator=(const pre_process_lossy_test_context_t&) = delete;

			// Returns true if the object space error stays within the dominant precision at each sample
			// when we replace each sample of a track with a lossy transform.
			// The functor 'lossy_transform_fn' returns the lossy transform from the raw transform.
			// When 'clamp_self_scale' is true, the scale of the tested track is clamped to its scale floor
			// so a zero or near-zero own scale does not hide rotation errors.
			template<class lossy_transform_fn_type>
			bool is_lossy_track_within_precision(uint32_t track_index, const lossy_transform_fn_type& lossy_transform_fn, bool clamp_self_scale)
			{
				initialize();
				prepare_track(track_index);

				const rigid_shell_metadata_t& shell = m_context.get_shell_metadata()[track_index];
				const track& track_ = m_track_list[track_index];
				const uint32_t parent_index = m_parent_indices[track_index];
				const rtm::vector4f vq_scale = rtm::vector_set(m_vq_scale);

				itransform_error_metric::calculate_error_args calculate_error_args;
				calculate_error_args.construct_sphere_shell(shell.local_shell_distance);
				calculate_error_args.transform0 = m_raw_object_transform;
				calculate_error_args.transform1 = m_object_pose + (track_index * m_transform_size);

				const rtm::scalarf precision_sq = rtm::scalar_set(shell.precision * shell.precision);

				for (uint32_t sample_index = 0; sample_index < m_num_samples; ++sample_index)
				{
					// The object space transform of our parent
					if (parent_index != k_invalid_track_index)
					{
						prepare_sample(parent_index, sample_index, vq_scale);
						std::memcpy(m_object_pose + (parent_index * m_transform_size), m_parent_object_transforms + (sample_index * m_transform_size), m_transform_size);
					}

					const rtm::vqvf raw_transform = get_transform_track_sample(track_, sample_index, vq_scale);
					m_local_pose[track_index] = raw_transform;
					update_object_pose(&track_index, 1, sample_index, false, clamp_self_scale);
					std::memcpy(m_raw_object_transform, m_object_pose + (track_index * m_transform_size), m_transform_size);

					const rtm::vqvf lossy_transform = lossy_transform_fn(raw_transform);
					m_local_pose[track_index] = lossy_transform;
					update_object_pose(&track_index, 1, sample_index, true, clamp_self_scale);

					const rtm::scalarf vtx_error_sq = m_error_metric.calculate_error_squared(calculate_error_args);

					// If our error exceeds the desired precision, we are not within tolerance
					if (rtm::scalar_greater_than(vtx_error_sq, precision_sq))
						return false;
				}

				// All samples were tested against the lossy transform and the error remained within tolerance
				return true;
			}

		private:
			void initialize()
			{
				if (m_is_initialized)
					return;

				m_is_initialized = true;

				const clip_topology_t& topology = *m_context.get_topology();

				m_chain_indices = allocate_type_array<uint32_t>(m_allocator, m_num_transforms);
				m_parent_indices = allocate_type_array<uint32_t>(m_allocator, m_num_transforms);
				for (uint32_t transform_index = 0; transform_index < m_num_transforms; ++transform_index)
					m_parent_indices[transform_index] = topology.transforms[transform_index].parent_index;

				// The error metric reads and writes each transform at its index in a full pose
				m_local_pose = allocate_type_array<rtm::vqvf>(m_allocator, m_num_transforms);
				m_local_pose_converted = m_needs_conversion ? allocate_type_array_aligned<uint8_t>(m_allocator, m_transform_size * m_num_transforms, 64) : nullptr;
				m_object_pose = allocate_type_array_aligned<uint8_t>(m_allocator, m_transform_size * m_num_transforms, 64);
				m_raw_object_transform = allocate_type_array_aligned<uint8_t>(m_allocator, m_transform_size, 64);
				m_parent_object_transforms = allocate_type_array_aligned<uint8_t>(m_allocator, m_transform_size * m_num_samples, 64);
			}

			// Builds the ancestor chain of the track one time for each track.
			// Each sample of the parent object space transform is computed on demand so tracks that fail early
			// do not compute the remaining samples.
			void prepare_track(uint32_t track_index)
			{
				if (track_index == m_prepared_transform_index)
					return;

				m_prepared_transform_index = track_index;
				m_num_prepared_samples = 0;
				m_chain_length = 0;

				const uint32_t parent_index = m_parent_indices[track_index];
				if (parent_index == k_invalid_track_index)
					return;	// The root has no parent: its local and object space transforms are equal

				// The chain from the root to our parent, the root first
				for (uint32_t chain_index = parent_index; chain_index != k_invalid_track_index; chain_index = m_parent_indices[chain_index])
					m_chain_indices[m_chain_length++] = chain_index;
				std::reverse(m_chain_indices, m_chain_indices + m_chain_length);
			}

			// Computes the object space transform of the parent for the requested sample when it is not cached yet
			void RTM_SIMD_CALL prepare_sample(uint32_t parent_index, uint32_t sample_index, rtm::vector4f_arg0 vq_scale)
			{
				if (sample_index < m_num_prepared_samples)
					return;

				ACL_ASSERT(sample_index == m_num_prepared_samples, "Samples must be prepared in order");

				for (uint32_t chain_index = 0; chain_index < m_chain_length; ++chain_index)
				{
					const uint32_t chain_transform_index = m_chain_indices[chain_index];
					m_local_pose[chain_transform_index] = get_transform_track_sample(m_track_list[chain_transform_index], sample_index, vq_scale);
				}

				update_object_pose(m_chain_indices, m_chain_length, sample_index, false, true);
				std::memcpy(m_parent_object_transforms + (sample_index * m_transform_size), m_object_pose + (parent_index * m_transform_size), m_transform_size);
				m_num_prepared_samples = sample_index + 1;
			}

			// Puts the local transforms of the dirty transforms in object space, the base applies to them
			// The parent of each dirty transform must be in the object space pose, or before it in the list
			// When 'clamp_scales' is true, each dirty transform scale is clamped to its scale floor after the base applies
			void update_object_pose(const uint32_t* dirty_transform_indices, uint32_t num_dirty_transforms, uint32_t sample_index, bool is_lossy, bool clamp_scales)
			{
				const transform_space_context_t& space_context = m_context.get_space_context();
				if (space_context.has_base())
				{
					// The additive applies to the source transforms, before the conversion
					itransform_error_metric::apply_additive_to_base_args apply_additive_to_base_args;
					apply_additive_to_base_args.dirty_transform_indices = dirty_transform_indices;
					apply_additive_to_base_args.num_dirty_transforms = num_dirty_transforms;
					apply_additive_to_base_args.base_transforms = space_context.get_base_pose(sample_index);
					apply_additive_to_base_args.local_transforms = m_local_pose;
					apply_additive_to_base_args.num_transforms = m_num_transforms;
					m_error_metric.apply_additive_to_base(apply_additive_to_base_args, m_local_pose);
				}

				if (clamp_scales)
				{
					const rigid_shell_metadata_t* shell_metadata = m_context.get_shell_metadata();
					for (uint32_t dirty_index = 0; dirty_index < num_dirty_transforms; ++dirty_index)
					{
						const uint32_t dirty_transform_index = dirty_transform_indices[dirty_index];
						const rigid_shell_metadata_t& dirty_shell = shell_metadata[dirty_transform_index];
						if (dirty_shell.needs_scale_clamp)
						{
							const rtm::vector4f floor = load_scale_floor(dirty_shell);
							m_local_pose[dirty_transform_index].scale = clamp_scale_to_floor(m_local_pose[dirty_transform_index].scale, floor);
						}
					}
				}

				if (m_needs_conversion)
				{
					itransform_error_metric::convert_transforms_args convert_transforms_args;
					convert_transforms_args.dirty_transform_indices = dirty_transform_indices;
					convert_transforms_args.num_dirty_transforms = num_dirty_transforms;
					convert_transforms_args.transforms = m_local_pose;
					convert_transforms_args.num_transforms = m_num_transforms;
					convert_transforms_args.sample_index = sample_index;
					convert_transforms_args.is_lossy = is_lossy;
					convert_transforms_args.is_additive_base = false;
					m_error_metric.convert_transforms(convert_transforms_args, m_local_pose_converted);
				}

				itransform_error_metric::local_to_object_space_args local_to_object_space_args;
				local_to_object_space_args.dirty_transform_indices = dirty_transform_indices;
				local_to_object_space_args.num_dirty_transforms = num_dirty_transforms;
				local_to_object_space_args.parent_transform_indices = m_parent_indices;
				local_to_object_space_args.local_transforms = m_needs_conversion ? static_cast<const void*>(m_local_pose_converted) : static_cast<const void*>(m_local_pose);
				local_to_object_space_args.num_transforms = m_num_transforms;
				m_error_metric.local_to_object_space(local_to_object_space_args, m_object_pose);
			}

			pre_process_context_t& m_context;
			iallocator& m_allocator;
			const track_array& m_track_list;
			const itransform_error_metric& m_error_metric;
			uint32_t m_num_transforms;
			uint32_t m_num_samples;
			bool m_needs_conversion;
			size_t m_transform_size;
			float m_vq_scale;

			bool m_is_initialized = false;
			uint32_t m_prepared_transform_index = k_invalid_track_index;
			uint32_t m_num_prepared_samples = 0;
			uint32_t m_chain_length = 0;

			uint32_t* m_chain_indices = nullptr;
			uint32_t* m_parent_indices = nullptr;
			rtm::vqvf* m_local_pose = nullptr;
			uint8_t* m_local_pose_converted = nullptr;
			uint8_t* m_object_pose = nullptr;
			uint8_t* m_raw_object_transform = nullptr;
			uint8_t* m_parent_object_transforms = nullptr;
		};

		inline bool RTM_SIMD_CALL pre_process_are_samples_constant(
			pre_process_lossy_test_context_t& test_context,
			uint32_t track_index,
			rtm::vector4f_arg0 reference,
			animation_track_type8 sub_track_type)
		{
			pre_process_constant_sub_track_fn lossy_transform_fn;
			lossy_transform_fn.reference = reference;
			lossy_transform_fn.sub_track_type = sub_track_type;

			const bool clamp_self_scale = sub_track_type == animation_track_type8::rotation;
			return test_context.is_lossy_track_within_precision(track_index, lossy_transform_fn, clamp_self_scale);
		}

		template<class track_array_type>
		inline void pre_process_sanitize_identity_rotations_impl(pre_process_context_t& context, track_array_type& track_list)
		{
			const uint32_t num_tracks = track_list.get_num_tracks();
			const uint32_t num_samples_per_track = track_list.get_num_samples_per_track();

			pre_process_lossy_test_context_t test_context(context);

			for (uint32_t track_index = 0; track_index < num_tracks; ++track_index)
			{
				typename track_array_type::track_member_type& track_ = track_list[track_index];

				// Skip the track when no sample changes
				bool has_changes = false;
				for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
				{
					const rtm::quatf rotation = track_[sample_index].rotation;
					if (!rtm::quat_near_equal(pre_process_sanitize_identity_rotation(rotation), rotation, 0.0F))
					{
						has_changes = true;
						break;
					}
				}

				if (!has_changes)
					continue;

				// The error metric tells if the rotation axis is visible
				if (!test_context.is_lossy_track_within_precision(track_index, pre_process_identity_rotation_fn(), true))
					continue;

				for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
					track_[sample_index].rotation = pre_process_sanitize_identity_rotation(track_[sample_index].rotation);
			}
		}

		inline void pre_process_sanitize_identity_rotations(pre_process_context_t& context)
		{
			if (context.settings.precision_policy == pre_process_precision_policy::lossless)
				return;	// This pre-process action is lossy, do nothing

			if (context.track_list.get_track_type() == track_type8::vqf)
				pre_process_sanitize_identity_rotations_impl(context, track_array_cast<track_array_vqf>(context.track_list));
			else if (context.track_list.get_track_type() == track_type8::vqsf)
				pre_process_sanitize_identity_rotations_impl(context, track_array_cast<track_array_vqsf>(context.track_list));
			else
				pre_process_sanitize_identity_rotations_impl(context, track_array_cast<track_array_vqvf>(context.track_list));
		}

		template<class track_array_type>
		inline void pre_process_sanitize_constant_and_default_tracks_transform_impl(
			pre_process_context_t& context,
			track_array_type& track_list,
			bool sanitize_constant,
			bool sanitize_default)
		{
			const uint32_t num_tracks = track_list.get_num_tracks();
			const uint32_t num_samples_per_track = track_list.get_num_samples_per_track();

			// A VQ track has no scale
			const bool has_scale = track_array_type::type != track_type8::vqf;

			pre_process_lossy_test_context_t test_context(context);

			// Iterate in any order, doesn't matter
			for (uint32_t track_index = 0; track_index < num_tracks; ++track_index)
			{
				typename track_array_type::track_member_type& track_ = track_list[track_index];
				const track_desc_transformf& desc = track_.get_description();

				// Test default before constant against the unmodified samples so a sub-track does not
				// collapse to sample 0 and then to the default value (which can double the error).
				bool replace_rotation = false;
				rtm::quatf new_rotation = track_[0].rotation;
				if (sanitize_default && pre_process_are_samples_constant(test_context, track_index, rtm::quat_to_vector(desc.default_value.rotation), animation_track_type8::rotation))
				{
					replace_rotation = true;
					new_rotation = desc.default_value.rotation;
				}
				else if (sanitize_constant && pre_process_are_samples_constant(test_context, track_index, rtm::quat_to_vector(new_rotation), animation_track_type8::rotation))
				{
					replace_rotation = true;
				}

				bool replace_translation = false;
				rtm::vector4f new_translation = pre_process_get_sample_translation(track_[0]);
				if (sanitize_default && pre_process_are_samples_constant(test_context, track_index, desc.default_value.translation, animation_track_type8::translation))
				{
					replace_translation = true;
					new_translation = desc.default_value.translation;
				}
				else if (sanitize_constant && pre_process_are_samples_constant(test_context, track_index, new_translation, animation_track_type8::translation))
				{
					replace_translation = true;
				}

				bool replace_scale = false;
				rtm::vector4f new_scale = rtm::vector_set(1.0F);
				if (has_scale)
				{
					// A VQS track uses the X component of the default scale
					const rtm::vector4f default_scale = get_transform_track_desc(track_, rtm::vector_set(1.0F)).default_value.scale;
					const rtm::vector4f reference_scale = get_transform_track_sample(track_, 0, rtm::vector_set(1.0F)).scale;

					if (sanitize_default && pre_process_are_samples_constant(test_context, track_index, default_scale, animation_track_type8::scale))
					{
						replace_scale = true;
						new_scale = default_scale;
					}
					else if (sanitize_constant && pre_process_are_samples_constant(test_context, track_index, reference_scale, animation_track_type8::scale))
					{
						replace_scale = true;
						new_scale = reference_scale;
					}
				}

				if (replace_rotation)
				{
					for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
						track_[sample_index].rotation = new_rotation;
				}

				if (replace_translation)
				{
					for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
						pre_process_set_sample_translation(track_[sample_index], new_translation);
				}

				if (replace_scale)
				{
					for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
						pre_process_set_sample_scale(track_[sample_index], new_scale);
				}
			}
		}

		inline void pre_process_sanitize_constant_and_default_tracks_transform(pre_process_context_t& context, bool sanitize_constant, bool sanitize_default)
		{
			if (context.settings.precision_policy == pre_process_precision_policy::lossless)
				return;	// This pre-process action is lossy, do nothing

			if (context.track_list.get_track_type() == track_type8::vqf)
				pre_process_sanitize_constant_and_default_tracks_transform_impl(context, track_array_cast<track_array_vqf>(context.track_list), sanitize_constant, sanitize_default);
			else if (context.track_list.get_track_type() == track_type8::vqsf)
				pre_process_sanitize_constant_and_default_tracks_transform_impl(context, track_array_cast<track_array_vqsf>(context.track_list), sanitize_constant, sanitize_default);
			else
				pre_process_sanitize_constant_and_default_tracks_transform_impl(context, track_array_cast<track_array_vqvf>(context.track_list), sanitize_constant, sanitize_default);
		}

		// Returns true if no track needs its scale: we can remove the scale of each track
		// The track list can contain vqvf or vqsf tracks
		inline bool pre_process_can_remove_scale(pre_process_context_t& context, const track_array& track_list)
		{
			const pre_process_settings_t& settings = context.settings;
			const bool is_lossy = settings.precision_policy == pre_process_precision_policy::lossy;

			// The scale of a VQ track is the identity of the additive format
			const rtm::vector4f identity_scale = rtm::vector_set(get_base_default_scale(settings.transform_base));

			const uint32_t num_tracks = track_list.get_num_tracks();
			const uint32_t num_samples_per_track = track_list.get_num_samples_per_track();

			pre_process_lossy_test_context_t test_context(context);

			for (uint32_t track_index = 0; track_index < num_tracks; ++track_index)
			{
				const track& track_ = track_list[track_index];

				bool is_identity = true;
				for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
				{
					if (!rtm::vector_all_near_equal3(get_transform_track_sample(track_, sample_index, identity_scale).scale, identity_scale, 0.0F))
					{
						is_identity = false;
						break;
					}
				}

				if (is_identity)
					continue;	// The samples have no scale

				// With the lossy policy, the error metric tells if the scale is visible
				if (!is_lossy || !pre_process_are_samples_constant(test_context, track_index, identity_scale, animation_track_type8::scale))
					return false;	// This track needs its scale
			}

			return true;
		}

		// Returns true if no track needs a non-uniform scale: we can use a uniform scale for each track
		inline bool pre_process_can_use_uniform_scale(pre_process_context_t& context, const track_array_vqvf& track_list)
		{
			const bool is_lossy = context.settings.precision_policy == pre_process_precision_policy::lossy;

			const uint32_t num_tracks = track_list.get_num_tracks();
			const uint32_t num_samples_per_track = track_list.get_num_samples_per_track();

			pre_process_lossy_test_context_t test_context(context);

			for (uint32_t track_index = 0; track_index < num_tracks; ++track_index)
			{
				const track_vqvf& track_ = track_list[track_index];

				bool is_uniform = true;
				for (uint32_t sample_index = 0; sample_index < num_samples_per_track; ++sample_index)
				{
					if (!pre_process_is_scale_uniform(track_[sample_index].scale))
					{
						is_uniform = false;
						break;
					}
				}

				if (is_uniform)
					continue;	// The samples have a uniform scale

				// With the lossy policy, the error metric tells if the non-uniform scale is visible
				if (!is_lossy || !test_context.is_lossy_track_within_precision(track_index, pre_process_uniform_scale_fn(), false))
					return false;	// This track needs its non-uniform scale
			}

			return true;
		}

		// Returns how much scale information a transform type holds: none (vqf), uniform (vqsf), or 3D (vqvf)
		inline uint32_t pre_process_get_scale_rank(track_type8 type)
		{
			switch (type)
			{
			case track_type8::vqf:	return 0;
			case track_type8::vqsf:	return 1;
			case track_type8::vqvf:
			default:				return 2;
			}
		}

		// Builds a track list of the target type from transform tracks
		// Each sample is first a VQV transform, see 'get_transform_track_sample'
		template<class target_track_array_type>
		inline void pre_process_build_transform_tracks(pre_process_context_t& context, const track_array& track_list, target_track_array_type& out_track_list)
		{
			using target_track_type = typename target_track_array_type::track_member_type;
			const track_type8 target_type = context.settings.transform_type;
			ACL_ASSERT(target_type == target_track_array_type::type, "Unexpected target type");

			// A VQ track has no scale, its new scale is the identity of the additive format
			const rtm::vector4f identity_scale = rtm::vector_set(get_base_default_scale(context.settings.transform_base));

			const uint32_t num_tracks = track_list.get_num_tracks();
			const uint32_t num_samples = track_list.get_num_samples_per_track();
			const double sample_rate = track_list.get_sample_rate();

			out_track_list.set_name(track_list.get_name());
			out_track_list.set_looping_policy(track_list.get_looping_policy());
			out_track_list.set_transform_space(track_list.get_transform_space());
			out_track_list.set_playback_scale(track_list.get_playback_scale());

			for (uint32_t track_index = 0; track_index < num_tracks; ++track_index)
			{
				const track& track_ = track_list[track_index];

				track_desc_transformf desc = get_transform_track_desc(track_, identity_scale);
				if (target_type == track_type8::vqf)
					desc.default_value.scale = rtm::vector_set(1.0F);	// A VQ track has no scale, ACL ignores the scale of its default value
				else if (target_type == track_type8::vqsf)
					desc.default_value.scale = rtm::vector_set(pre_process_get_uniform_scale(desc.default_value.scale));

				target_track_type target_track = target_track_type::make_reserve(desc, context.allocator, num_samples, sample_rate);
				target_track.set_name(track_.get_name());

				for (uint32_t sample_index = 0; sample_index < num_samples; ++sample_index)
					pre_process_set_sample(get_transform_track_sample(track_, sample_index, identity_scale), target_track[sample_index]);

				out_track_list[track_index] = std::move(target_track);
			}
		}

		inline void pre_process_convert_transform_type(pre_process_context_t& context)
		{
			const pre_process_settings_t& settings = context.settings;
			track_array& track_list = context.track_list;

			const track_type8 source_type = track_list.get_track_type();
			const track_type8 target_type = settings.transform_type;
			if (source_type == target_type)
				return;	// Nothing to do

			// A promotion (for example vqf -> vqsf) always succeeds
			// A demotion (for example vqvf -> vqsf) happens only when no track needs the scale it removes
			if (pre_process_get_scale_rank(target_type) < pre_process_get_scale_rank(source_type))
			{
				if (target_type == track_type8::vqf)
				{
					if (!pre_process_can_remove_scale(context, track_list))
						return;
				}
				else if (!pre_process_can_use_uniform_scale(context, track_array_cast<track_array_vqvf>(track_list)))
					return;
			}

			iallocator& allocator = context.allocator;
			const uint32_t num_tracks = track_list.get_num_tracks();

			if (target_type == track_type8::vqf)
			{
				track_array_vqf target_tracks(allocator, num_tracks);
				pre_process_build_transform_tracks(context, track_list, target_tracks);
				track_list = std::move(target_tracks);
			}
			else if (target_type == track_type8::vqsf)
			{
				track_array_vqsf target_tracks(allocator, num_tracks);
				pre_process_build_transform_tracks(context, track_list, target_tracks);
				track_list = std::move(target_tracks);
			}
			else
			{
				track_array_vqvf target_tracks(allocator, num_tracks);
				pre_process_build_transform_tracks(context, track_list, target_tracks);
				track_list = std::move(target_tracks);
			}
		}
	}

	ACL_IMPL_VERSION_NAMESPACE_END
}

ACL_IMPL_DEPRECATION_WARNING_POP

ACL_IMPL_FILE_PRAGMA_POP

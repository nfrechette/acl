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

#include <acl/core/additive_utils.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cstring>

using namespace acl;
using namespace rtm;

namespace
{
	// Standard Hamilton product H(a, b): applies b first, then a.
	// Matches Unreal Engine VectorQuaternionMultiply(a, b) and FQuat::operator*(a, b).
	quatf quat_mul_hamilton(quatf_arg0 a, quatf_arg1 b)
	{
		const float ax = quat_get_x(a);
		const float ay = quat_get_y(a);
		const float az = quat_get_z(a);
		const float aw = quat_get_w(a);

		const float bx = quat_get_x(b);
		const float by = quat_get_y(b);
		const float bz = quat_get_z(b);
		const float bw = quat_get_w(b);

		const float x = (aw * bx) + (ax * bw) + (ay * bz) - (az * by);
		const float y = (aw * by) - (ax * bz) + (ay * bw) + (az * bx);
		const float z = (aw * bz) + (ax * by) - (ay * bx) + (az * bw);
		const float w = (aw * bw) - (ax * bx) - (ay * by) - (az * bz);
		return quat_set(x, y, z, w);
	}

	bool quat_represents_same_rotation(quatf_arg0 a, quatf_arg1 b, float threshold)
	{
		return quat_near_equal(a, b, threshold) || quat_near_equal(a, quat_neg(b), threshold);
	}
}

TEST_CASE("additive clip format names", "[core][additive]")
{
	CHECK(std::strcmp(get_additive_clip_format_name(additive_clip_format8::none), "none") == 0);
	CHECK(std::strcmp(get_additive_clip_format_name(additive_clip_format8::relative), "relative") == 0);
	CHECK(std::strcmp(get_additive_clip_format_name(additive_clip_format8::additive0), "additive0") == 0);
	CHECK(std::strcmp(get_additive_clip_format_name(additive_clip_format8::additive1), "additive1") == 0);
	CHECK(std::strcmp(get_additive_clip_format_name(additive_clip_format8::custom), "custom") == 0);

	additive_clip_format8 format = additive_clip_format8::none;
	CHECK(get_additive_clip_format("none", format));
	CHECK(format == additive_clip_format8::none);
	CHECK(get_additive_clip_format("relative", format));
	CHECK(format == additive_clip_format8::relative);
	CHECK(get_additive_clip_format("additive0", format));
	CHECK(format == additive_clip_format8::additive0);
	CHECK(get_additive_clip_format("additive1", format));
	CHECK(format == additive_clip_format8::additive1);
	CHECK(get_additive_clip_format("custom", format));
	CHECK(format == additive_clip_format8::custom);
	CHECK_FALSE(get_additive_clip_format("invalid", format));
}

TEST_CASE("additive0 rotation order and round trip", "[core][additive]")
{
	// Two rotations around different axes so the multiplication order matters
	const quatf base_rot = quat_normalize(quat_set(0.3F, -0.5F, 0.2F, 0.78F));
	const quatf target_rot = quat_normalize(quat_set(-0.4F, 0.2F, 0.6F, 0.66F));

	const vqvf base = vqv_set(base_rot, vector_set(1.0F, -2.0F, 3.0F), vector_set(2.0F, 0.5F, 4.0F));
	const vqvf target = vqv_set(target_rot, vector_set(-4.0F, 5.0F, 1.5F), vector_set(3.0F, 1.5F, -2.0F));

	const vqvf delta = convert_to_additive0(base, target);

	// additive0 uses Hamilton H(base^-1, target) for the delta and H(base, delta) to apply it
	const quatf expected_delta_rot = quat_mul_hamilton(quat_conjugate(base_rot), target_rot);
	CHECK(quat_represents_same_rotation(delta.rotation, expected_delta_rot, 1.0E-5F));

	const vqvf combined = transform_add0(base, delta);
	const quatf expected_combined_rot = quat_mul_hamilton(base_rot, delta.rotation);
	CHECK(quat_represents_same_rotation(combined.rotation, expected_combined_rot, 1.0E-5F));
	CHECK(quat_represents_same_rotation(combined.rotation, target.rotation, 1.0E-5F));
	CHECK(vector_all_near_equal3(combined.translation, target.translation, 1.0E-5F));
	CHECK(vector_all_near_equal3(combined.scale, target.scale, 1.0E-5F));

	const vqvf via_apply = apply_additive_to_base(additive_clip_format8::additive0, base, delta);
	CHECK(quat_near_equal(via_apply.rotation, combined.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(via_apply.translation, combined.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(via_apply.scale, combined.scale, 1.0E-6F));

	const vqvf no_scale = transform_add0_no_scale(base, delta);
	CHECK(quat_near_equal(no_scale.rotation, combined.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(no_scale.translation, combined.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(no_scale.scale, vector_set(1.0F), 1.0E-6F));

	const vqvf via_apply_no_scale = apply_additive_to_base_no_scale(additive_clip_format8::additive0, base, delta);
	CHECK(quat_near_equal(via_apply_no_scale.rotation, no_scale.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(via_apply_no_scale.translation, no_scale.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(via_apply_no_scale.scale, vector_set(1.0F), 1.0E-6F));
}

TEST_CASE("additive1 rotation order matches Unreal Engine and round trips", "[core][additive]")
{
	// Two rotations around different axes so the multiplication order matters
	const quatf base_rot = quat_normalize(quat_set(0.3F, -0.5F, 0.2F, 0.78F));
	const quatf target_rot = quat_normalize(quat_set(-0.4F, 0.2F, 0.6F, 0.66F));

	const vqvf base = vqv_set(base_rot, vector_set(1.0F, -2.0F, 3.0F), vector_set(2.0F, 0.5F, 4.0F));
	const vqvf target = vqv_set(target_rot, vector_set(-4.0F, 5.0F, 1.5F), vector_set(3.0F, 1.5F, -2.0F));

	const vqvf delta = convert_to_additive1(base, target);

	// Unreal Engine ConvertTransformToAdditive stores Delta = H(Target, Base^-1)
	const quatf ue_delta_rot = quat_mul_hamilton(target_rot, quat_conjugate(base_rot));
	CHECK(quat_represents_same_rotation(delta.rotation, ue_delta_rot, 1.0E-5F));

	// Verify the scale offset is (target / base) - 1.0
	const vector4f expected_delta_scale = vector_set(0.5F, 2.0F, -1.5F);
	CHECK(vector_all_near_equal3(delta.scale, expected_delta_scale, 1.0E-5F));

	// Unreal Engine AccumulateWithAdditiveScale computes Result = H(Delta, Base)
	const vqvf combined = transform_add1(base, delta);
	const quatf ue_combined_rot = quat_mul_hamilton(delta.rotation, base_rot);
	CHECK(quat_represents_same_rotation(combined.rotation, ue_combined_rot, 1.0E-5F));
	CHECK(quat_represents_same_rotation(combined.rotation, target.rotation, 1.0E-5F));
	CHECK(vector_all_near_equal3(combined.translation, target.translation, 1.0E-5F));
	CHECK(vector_all_near_equal3(combined.scale, target.scale, 1.0E-5F));

	// Confirm additive0 and additive1 do not produce the same rotation on this pair
	const vqvf add0_with_ue_delta = transform_add0(base, delta);
	CHECK_FALSE(quat_represents_same_rotation(add0_with_ue_delta.rotation, target.rotation, 0.1F));

	const vqvf via_apply = apply_additive_to_base(additive_clip_format8::additive1, base, delta);
	CHECK(quat_near_equal(via_apply.rotation, combined.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(via_apply.translation, combined.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(via_apply.scale, combined.scale, 1.0E-6F));

	const vqvf no_scale = transform_add1_no_scale(base, delta);
	CHECK(quat_near_equal(no_scale.rotation, combined.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(no_scale.translation, combined.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(no_scale.scale, vector_set(1.0F), 1.0E-6F));

	const vqvf via_apply_no_scale = apply_additive_to_base_no_scale(additive_clip_format8::additive1, base, delta);
	CHECK(quat_near_equal(via_apply_no_scale.rotation, no_scale.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(via_apply_no_scale.translation, no_scale.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(via_apply_no_scale.scale, vector_set(1.0F), 1.0E-6F));

	// Identity additive1 delta has scale 0.0 and returns the base transform
	const vqvf identity_add1 = vqv_set(quatf(quat_identity()), vector_set(0.0F), vector_set(0.0F));
	const vqvf with_identity = transform_add1(base, identity_add1);
	CHECK(quat_near_equal(with_identity.rotation, base.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(with_identity.translation, base.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(with_identity.scale, base.scale, 1.0E-6F));
}

TEST_CASE("relative and none additive formats", "[core][additive]")
{
	const quatf base_rot = quat_normalize(quat_set(0.3F, -0.5F, 0.2F, 0.78F));
	const quatf target_rot = quat_normalize(quat_set(-0.4F, 0.2F, 0.6F, 0.66F));

	// Uniform scale so vqv_mul and vqv_inverse round trip without shear
	const vqvf base = vqv_set(base_rot, vector_set(1.0F, -2.0F, 3.0F), vector_set(2.0F));
	const vqvf target = vqv_set(target_rot, vector_set(-4.0F, 5.0F, 1.5F), vector_set(0.5F));

	const vqvf delta = convert_to_relative(base, target);
	const vqvf combined = apply_additive_to_base(additive_clip_format8::relative, base, delta);
	CHECK(quat_represents_same_rotation(combined.rotation, target.rotation, 1.0E-5F));
	CHECK(vector_all_near_equal3(combined.translation, target.translation, 1.0E-5F));
	CHECK(vector_all_near_equal3(combined.scale, target.scale, 1.0E-5F));

	const vqvf none_result = apply_additive_to_base(additive_clip_format8::none, base, target);
	CHECK(quat_near_equal(none_result.rotation, target.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(none_result.translation, target.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(none_result.scale, target.scale, 1.0E-6F));

	const vqvf none_no_scale = apply_additive_to_base_no_scale(additive_clip_format8::none, base, target);
	CHECK(quat_near_equal(none_no_scale.rotation, target.rotation, 1.0E-6F));
	CHECK(vector_all_near_equal3(none_no_scale.translation, target.translation, 1.0E-6F));
	CHECK(vector_all_near_equal3(none_no_scale.scale, target.scale, 1.0E-6F));
}

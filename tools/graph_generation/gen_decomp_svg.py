import argparse
import json
import math
import os
import re
import sys
import zipfile

# Writes the SVG charts of docs/decompression_performance.md from the results of acl_decompressor.
# The input is a directory with one zip file for each platform and version: 'decomp-stats-<platform>-<version>.zip'.
# Each directory in a zip file that holds a 'benchmark_results.json' file is one run.
# The highest version is the current release. The next lower version is the baseline of the delta charts.
# See 'Comparing two releases' in docs/graph_generation.md for how to measure the two versions.
# The SVG files use only the Python standard library: no plotting package is necessary.

FUNC_POSE = 0
FUNC_BONE = 1
FUNC_NAMES = { FUNC_POSE: 'decompress_pose', FUNC_BONE: 'decompress_bone' }

# The clips of the Matinee fight scene have this prefix. All other clips are regression clips.
MATINEE_CLIP_PREFIX = 'Trooper_'

TIME_UNIT_TO_US = { 'ns': 0.001, 'us': 1.0, 'ms': 1000.0, 's': 1000000.0 }

STATS_ZIP_RE = re.compile(r'^decomp-stats-(?P<platform>.+)-(?P<version>\d+\.\d+\.\d+)\.zip$')
RESULTS_FILE_NAME = 'benchmark_results.json'

# The label and the order of the rows of each platform. A platform that is not in this list shows its name, after the others.
PLATFORM_LABELS = [
	('vs2026-x64-v3', 'Ryzen 2950X x64 (VS 2026, x86-64-v3)'),
	('osx-arm64', 'M1 Max arm64 (macOS)'),
	('ios-arm64', 'iPad Pro 10.5 arm64'),
	('p9-arm64', 'Pixel 9 arm64'),
]

# The charts show forward playback with a cold CPU cache
DIRECTION_FORWARD = 0
TEMPERATURE_COLD = 1
RUN_NAME_RE = re.compile(r'^(?P<clip>.+?)\.acl/[^/]*/Dir:(?P<dir>\d+)/Func:(?P<func>\d+)/Temp:(?P<temp>\d+)/')

# Colors (light surface only: the SVG has an opaque white background to stay legible in a dark theme)
SURFACE = '#ffffff'
TEXT_PRIMARY = '#191919'
TEXT_SECONDARY = '#666666'
GRID = '#e6e6e6'
AXIS = '#b3b3b3'
ROW_SEPARATOR = '#f0f0f0'
DOT = '#257de0'
FASTER = '#257de0'
SLOWER = '#ec4647'
NEUTRAL = '#9c9c9c'

FONT_FAMILY = 'system-ui, -apple-system, \'Segoe UI\', Roboto, Helvetica, Arial, sans-serif'
CHART_WIDTH = 880

# A change in time below this value (in percent) shows as neutral in the delta charts
DELTA_NEUTRAL_PERCENT = 1.0

def read_run_medians(json_data):
	"""Returns a dictionary: (clip, function) -> median time in microseconds, for forward playback with a cold CPU cache"""
	medians = {}
	for bench in json_data['benchmarks']:
		if bench.get('run_type') != 'aggregate' or bench.get('aggregate_name') != 'median':
			continue

		matches = RUN_NAME_RE.search(bench['run_name'])
		if matches is None:
			continue

		if int(matches.group('dir')) != DIRECTION_FORWARD or int(matches.group('temp')) != TEMPERATURE_COLD:
			continue

		key = (matches.group('clip'), int(matches.group('func')))
		medians[key] = bench['real_time'] * TIME_UNIT_TO_US[bench['time_unit']]

	return medians

def read_stats_zip(zip_path):
	"""Reads each run of a zip file. Returns the smallest median of the runs for each clip and function."""
	result = None
	num_runs = 0
	with zipfile.ZipFile(zip_path) as zip_file:
		for name in sorted(zip_file.namelist()):
			# Zip files made on Windows can use '\\' as the path separator
			path = name.replace('\\', '/')
			if os.path.basename(path) != RESULTS_FILE_NAME or path.startswith('__MACOSX/'):
				continue

			try:
				json_data = json.loads(zip_file.read(name).decode('utf-8'))
			except ValueError as error:
				print('Error: failed to parse {} in {} ({})'.format(path, zip_path, error))
				sys.exit(1)

			medians = read_run_medians(json_data)
			if len(medians) == 0:
				print('Error: {} in {} has no median for forward playback with a cold CPU cache'.format(path, zip_path))
				sys.exit(1)

			num_runs += 1
			if result is None:
				result = medians
			else:
				keys = set(result.keys()) & set(medians.keys())
				result = { key: min(result[key], medians[key]) for key in keys }

	if result is None:
		print('Error: {} has no {} file'.format(zip_path, RESULTS_FILE_NAME))
		sys.exit(1)

	print('Read {} ({} runs)'.format(zip_path, num_runs))
	return result

def find_stats_zips(input_dir):
	"""Returns a dictionary: version tuple -> { platform -> zip path }"""
	result = {}
	for file_name in sorted(os.listdir(input_dir)):
		matches = STATS_ZIP_RE.match(file_name)
		if matches is None:
			continue

		version = tuple(int(value) for value in matches.group('version').split('.'))
		result.setdefault(version, {})[matches.group('platform')] = os.path.join(input_dir, file_name)

	return result

def format_version(version):
	"""Formats (2, 2, 0) as '2.2' and (2, 2, 1) as '2.2.1'"""
	if version[2] == 0:
		return '{}.{}'.format(version[0], version[1])
	return '{}.{}.{}'.format(*version)

def sort_platforms(platforms):
	"""Returns the platform names in the order of PLATFORM_LABELS, then the others in alphabetical order"""
	known = [platform for (platform, label) in PLATFORM_LABELS if platform in platforms]
	others = sorted(platform for platform in platforms if platform not in known)
	return known + others

def get_platform_label(platform):
	for (name, label) in PLATFORM_LABELS:
		if name == platform:
			return label
	return platform

def get_clips(medians):
	return sorted(set(clip for (clip, func) in medians.keys()))

def is_matinee_clip(clip):
	return clip.startswith(MATINEE_CLIP_PREFIX)

########################################################################################################################
# Number and axis helpers

def format_us(value):
	if value < 1.0:
		return '{:.3f}'.format(value)
	if value < 10.0:
		return '{:.2f}'.format(value)
	if value < 100.0:
		return '{:.1f}'.format(value)
	return '{:.0f}'.format(value)

def format_tick(value):
	text = '{:.6g}'.format(value)
	return '0' if text == '-0' else text

def format_percent(value):
	return '{:+.1f}%'.format(value)

def nice_step(raw_step):
	exponent = math.floor(math.log10(raw_step))
	base = 10.0 ** exponent
	for multiplier in [1.0, 2.0, 2.5, 5.0, 10.0]:
		if raw_step <= multiplier * base:
			return multiplier * base
	return 10.0 * base

def linear_ticks(lower, upper, max_tick_count = 7):
	step = nice_step((upper - lower) / max(max_tick_count - 1, 1))
	first = math.floor(lower / step + 1.0e-9) * step
	last = math.ceil(upper / step - 1.0e-9) * step
	count = int(round((last - first) / step))
	return [first + i * step for i in range(count + 1)]

def log_ticks(lower, upper):
	exponent = math.floor(math.log10(lower))
	ticks = []
	while True:
		for multiplier in [1.0, 2.0, 5.0]:
			value = multiplier * (10.0 ** exponent)
			ticks.append(value)
			if value >= upper:
				break
		if ticks[-1] >= upper:
			break
		exponent += 1

	# Keep the largest tick at or below the lower bound so that the axis starts on a tick
	start = 0
	for i, tick in enumerate(ticks):
		if tick <= lower:
			start = i
	return ticks[start:]

def text_width(text, font_size):
	# Approximation of the width of the text in a proportional sans-serif font, only used for the layout
	return len(text) * font_size * 0.58

def escape(text):
	return text.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;').replace('"', '&quot;')

########################################################################################################################
# SVG writer

class svg_document:
	def __init__(self, width, height, title, description):
		self.width = width
		self.height = height
		self.title = title
		self.description = description
		self.elements = []

	def add(self, element):
		self.elements.append(element)

	def text(self, x, y, text, size = 13, color = TEXT_PRIMARY, anchor = 'start', weight = None, raw = False):
		weight_attr = ' font-weight="{}"'.format(weight) if weight else ''
		anchor_attr = ' text-anchor="{}"'.format(anchor) if anchor != 'start' else ''
		content = text if raw else escape(text)
		self.add('<text x="{:.1f}" y="{:.1f}" font-size="{}" fill="{}"{}{}>{}</text>'.format(x, y, size, color, anchor_attr, weight_attr, content))

	def line(self, x1, y1, x2, y2, color, width = 1.0):
		self.add('<line x1="{:.1f}" y1="{:.1f}" x2="{:.1f}" y2="{:.1f}" stroke="{}" stroke-width="{}"/>'.format(x1, y1, x2, y2, color, width))

	def circle(self, x, y, radius, color, tooltip = None, opacity = None):
		opacity_attr = ' fill-opacity="{}"'.format(opacity) if opacity is not None else ''
		if tooltip:
			self.add('<circle cx="{:.1f}" cy="{:.1f}" r="{}" fill="{}"{} stroke="{}" stroke-width="1"><title>{}</title></circle>'.format(x, y, radius, color, opacity_attr, SURFACE, escape(tooltip)))
		else:
			self.add('<circle cx="{:.1f}" cy="{:.1f}" r="{}" fill="{}"{} stroke="{}" stroke-width="1"/>'.format(x, y, radius, color, opacity_attr, SURFACE))

	def write(self, file_path):
		lines = []
		lines.append('<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{1}" viewBox="0 0 {0} {1}" role="img" aria-labelledby="chart-title chart-desc">'.format(self.width, self.height))
		lines.append('<title id="chart-title">{}</title>'.format(escape(self.title)))
		lines.append('<desc id="chart-desc">{}</desc>'.format(escape(self.description)))
		lines.append('<rect width="100%" height="100%" fill="{}"/>'.format(SURFACE))
		lines.append('<g font-family="{}">'.format(escape(FONT_FAMILY)))
		lines.extend(self.elements)
		lines.append('</g>')
		lines.append('</svg>')

		with open(file_path, 'w', newline = '\n') as file:
			file.write('\n'.join(lines))
			file.write('\n')

		print('Wrote {}'.format(file_path))

def add_header(doc, title, subtitle):
	doc.text(16, 28, title, size = 17, weight = '600')
	doc.text(16, 50, subtitle, size = 13, color = TEXT_SECONDARY)

def swarm_offsets(xs, radius, max_offset):
	"""Returns a vertical offset for each x position so that the dots do not overlap (a simple beeswarm)"""
	order = sorted(range(len(xs)), key = lambda i: xs[i])
	offsets = [0.0] * len(xs)
	placed = []
	min_distance = 2.0 * radius + 1.0
	step = radius
	for i in order:
		candidates = [0.0]
		k = 1
		while k * step <= max_offset:
			candidates.extend([k * step, -k * step])
			k += 1

		best = candidates[0]
		for candidate in candidates:
			collides = False
			for (px, py) in placed:
				if abs(px - xs[i]) < min_distance and math.hypot(px - xs[i], py - candidate) < min_distance:
					collides = True
					break
			if not collides:
				best = candidate
				break

		offsets[i] = best
		placed.append((xs[i], best))

	return offsets

def median(values):
	values = sorted(values)
	count = len(values)
	if count % 2 == 1:
		return values[count // 2]
	return 0.5 * (values[count // 2 - 1] + values[count // 2])

########################################################################################################################
# Charts

def write_strip_chart(file_path, title, subtitle, axis_title, rows, x_ticks, value_to_text, color_fn, summary_label, description, axis_ends = None):
	"""
	One row per platform, one dot per clip.
	rows: list of (label, sublabel or None, [(clip, value)], summary text)
	axis_ends: optional (left text, right text) under the two ends of the axis
	"""
	row_height = 52
	dot_radius = 4.5
	label_width = max(max(text_width(label, 13) for (label, sublabel, values, summary) in rows), 120) + 28
	summary_width = max(max(text_width(summary, 13) for (label, sublabel, values, summary) in rows), text_width(summary_label, 12)) + 28

	plot_left = label_width
	plot_right = CHART_WIDTH - summary_width
	plot_top = 92
	plot_bottom = plot_top + row_height * len(rows)
	height = plot_bottom + 62

	x_min = x_ticks[0]
	x_max = x_ticks[-1]
	def to_x(value):
		return plot_left + (value - x_min) / (x_max - x_min) * (plot_right - plot_left)

	doc = svg_document(CHART_WIDTH, height, title, description)
	add_header(doc, title, subtitle)

	# Summary column header
	doc.text(CHART_WIDTH - 16, plot_top - 10, summary_label, size = 12, color = TEXT_SECONDARY, anchor = 'end')

	# Grid and axis
	for tick in x_ticks:
		x = to_x(tick)
		is_zero = abs(tick) < 1.0e-12
		doc.line(x, plot_top, x, plot_bottom, TEXT_PRIMARY if is_zero and x_min < 0.0 else GRID, 1.0)
		doc.text(x, plot_bottom + 18, format_tick(tick), size = 12, color = TEXT_SECONDARY, anchor = 'middle')
	doc.line(plot_left, plot_bottom, plot_right, plot_bottom, AXIS, 1.0)
	doc.text((plot_left + plot_right) * 0.5, plot_bottom + 40, axis_title, size = 12, color = TEXT_SECONDARY, anchor = 'middle')
	if axis_ends:
		doc.text(plot_left, plot_bottom + 40, axis_ends[0], size = 12, color = TEXT_SECONDARY)
		doc.text(plot_right, plot_bottom + 40, axis_ends[1], size = 12, color = TEXT_SECONDARY, anchor = 'end')

	for row_index, (label, sublabel, values, summary) in enumerate(rows):
		row_top = plot_top + row_index * row_height
		center_y = row_top + row_height * 0.5
		if row_index > 0:
			doc.line(16, row_top, CHART_WIDTH - 16, row_top, ROW_SEPARATOR, 1.0)

		if sublabel:
			doc.text(plot_left - 14, center_y - 3, label, size = 13, anchor = 'end')
			doc.text(plot_left - 14, center_y + 13, sublabel, size = 11, color = TEXT_SECONDARY, anchor = 'end')
		else:
			doc.text(plot_left - 14, center_y + 4.5, label, size = 13, anchor = 'end')

		xs = [to_x(value) for (clip, value) in values]
		offsets = swarm_offsets(xs, dot_radius, row_height * 0.5 - dot_radius - 3)
		for (clip, value), x, offset in zip(values, xs, offsets):
			doc.circle(x, center_y + offset, dot_radius, color_fn(value), tooltip = '{}: {}'.format(clip, value_to_text(value)), opacity = 0.85)

		row_median = median([value for (clip, value) in values])
		median_x = to_x(row_median)
		doc.line(median_x, center_y - 17, median_x, center_y + 17, TEXT_PRIMARY, 2.0)

		doc.text(CHART_WIDTH - 16, center_y + 4.5, summary, size = 13, anchor = 'end')

	doc.write(file_path)

def write_dot_table_chart(file_path, title, subtitle, axis_title, groups, platform_labels, description):
	"""
	One group of rows per clip, one row per platform, a log scale.
	groups: list of (clip, [value per platform])
	"""
	row_height = 22
	group_gap = 12
	dot_radius = 5
	clip_label_width = max(text_width(clip, 13) for (clip, values) in groups) + 24
	platform_label_width = max(text_width(label, 12) for label in platform_labels) + 20
	plot_left = 16 + clip_label_width + platform_label_width
	plot_right = CHART_WIDTH - 72
	plot_top = 78
	group_height = row_height * len(platform_labels)
	plot_bottom = plot_top + len(groups) * group_height + (len(groups) - 1) * group_gap + 8
	height = plot_bottom + 62

	# The axis starts on a tick and ends after the largest value, with room for its label
	all_values = [value for (clip, values) in groups for value in values]
	axis_max = max(all_values) * 1.4
	ticks = [tick for tick in log_ticks(min(all_values) / 1.15, axis_max) if tick <= axis_max]
	log_min = math.log10(ticks[0])
	log_max = math.log10(axis_max)
	def to_x(value):
		return plot_left + (math.log10(value) - log_min) / (log_max - log_min) * (plot_right - plot_left)

	doc = svg_document(CHART_WIDTH, height, title, description)
	add_header(doc, title, subtitle)

	for tick in ticks:
		x = to_x(tick)
		doc.line(x, plot_top - 4, x, plot_bottom, GRID, 1.0)
		doc.text(x, plot_bottom + 18, format_tick(tick), size = 12, color = TEXT_SECONDARY, anchor = 'middle')
	doc.line(plot_left, plot_bottom, plot_right, plot_bottom, AXIS, 1.0)
	doc.text((plot_left + plot_right) * 0.5, plot_bottom + 40, axis_title, size = 12, color = TEXT_SECONDARY, anchor = 'middle')

	for group_index, (clip, values) in enumerate(groups):
		group_top = plot_top + group_index * (group_height + group_gap)
		if group_index > 0:
			separator_y = group_top - group_gap * 0.5
			doc.line(16, separator_y, CHART_WIDTH - 16, separator_y, ROW_SEPARATOR, 1.0)

		doc.text(16, group_top + group_height * 0.5 + 4.5, clip, size = 13, weight = '600')

		for row_index, (label, value) in enumerate(zip(platform_labels, values)):
			center_y = group_top + row_index * row_height + row_height * 0.5
			x = to_x(value)
			doc.text(plot_left - 12, center_y + 4, label, size = 12, color = TEXT_SECONDARY, anchor = 'end')
			doc.line(plot_left, center_y, x, center_y, GRID, 1.0)
			doc.circle(x, center_y, dot_radius, DOT, tooltip = '{} on {}: {} us'.format(clip, label, format_us(value)))
			doc.text(x + dot_radius + 5, center_y + 4, format_us(value), size = 12)

	doc.write(file_path)

########################################################################################################################

def make_platform_rows(platforms, func, clips):
	rows = []
	for platform in platforms:
		values = [(clip, platform['medians'][(clip, func)]) for clip in clips]
		rows.append((platform['header'], None, values, '{} us'.format(format_us(median([value for (clip, value) in values])))))
	return rows

def write_regression_charts(platforms, clips, version, output_dir, prefix):
	subtitle = 'Median time of one call, forward playback, cold CPU cache. Each dot is one of the {} clips. The bar shows the median.'.format(len(clips))
	for func in [FUNC_POSE, FUNC_BONE]:
		func_name = FUNC_NAMES[func]
		rows = make_platform_rows(platforms, func, clips)
		x_max = max(value for (label, sublabel, values, summary) in rows for (clip, value) in values)
		ticks = linear_ticks(0.0, x_max * 1.03)
		title = '{} in the regression clips (ACL {})'.format(func_name, version)
		description = '{}: the median time of each of the {} regression clips on each platform.'.format(title, len(clips))
		file_path = os.path.join(output_dir, '{}_{}_regression.svg'.format(prefix, func_name.split('_')[1]))
		write_strip_chart(file_path, title, subtitle, 'Time (us), lower is better', rows, ticks,
			lambda value: '{} us'.format(format_us(value)), lambda value: DOT, 'median', description)

def write_matinee_charts(platforms, clips, version, output_dir, prefix):
	platform_labels = [platform['header'] for platform in platforms]
	subtitle = 'Median time of one call, forward playback, cold CPU cache. The axis uses a log scale.'
	for func in [FUNC_POSE, FUNC_BONE]:
		func_name = FUNC_NAMES[func]
		groups = [(clip, [platform['medians'][(clip, func)] for platform in platforms]) for clip in clips]
		title = '{} in the Matinee fight scene (ACL {})'.format(func_name, version)
		description = '{}: the median time of each of the {} clips on each platform.'.format(title, len(clips))
		file_path = os.path.join(output_dir, '{}_{}_matinee.svg'.format(prefix, func_name.split('_')[1]))
		write_dot_table_chart(file_path, title, subtitle, 'Time (us, log scale), lower is better', groups, platform_labels, description)

def write_delta_charts(platforms, clips, version, baseline_version, output_dir, prefix):
	subtitle = 'Change of the median time of one call, ACL {} -> {}. Each dot is one of the {} clips. The bar shows the median.'.format(baseline_version, version, len(clips))
	def delta_color(value):
		if value <= -DELTA_NEUTRAL_PERCENT:
			return FASTER
		if value >= DELTA_NEUTRAL_PERCENT:
			return SLOWER
		return NEUTRAL

	for func in [FUNC_POSE, FUNC_BONE]:
		func_name = FUNC_NAMES[func]
		rows = []
		for platform in platforms:
			values = []
			for clip in clips:
				new_time = platform['medians'][(clip, func)]
				old_time = platform['baseline_medians'][(clip, func)]
				values.append((clip, (new_time / old_time - 1.0) * 100.0))
			rows.append((platform['header'], None, values, format_percent(median([value for (clip, value) in values]))))

		extent = max(abs(value) for (label, sublabel, values, summary) in rows for (clip, value) in values)
		extent = max(extent * 1.05, 5.0)
		ticks = linear_ticks(-extent, extent, 9)
		title = '{} speed change, ACL {} -> {}'.format(func_name, baseline_version, version)
		description = '{}: the change of the median time of each clip on each platform, in percent. A negative value is faster.'.format(title)
		file_path = os.path.join(output_dir, '{}_delta_{}.svg'.format(prefix, func_name.split('_')[1]))
		write_strip_chart(file_path, title, subtitle, 'Time change (%)', rows, ticks,
			format_percent, delta_color, 'median', description, axis_ends = ('<- faster', 'slower ->'))

def common_clips(platforms, key):
	clip_sets = [set(get_clips(platform[key])) for platform in platforms]
	clips = set.intersection(*clip_sets)
	for platform, clip_set in zip(platforms, clip_sets):
		missing = sorted(clips.symmetric_difference(clip_set))
		if missing:
			print('Warning: {} ({}) has clips that the other platforms do not have: {}'.format(platform['header'], key, ', '.join(missing)))

	result = []
	for clip in sorted(clips):
		has_all = all((clip, func) in platform[key] for platform in platforms for func in [FUNC_POSE, FUNC_BONE])
		if has_all:
			result.append(clip)
		else:
			print('Warning: clip {} has no result for each function on each platform, the script skips it'.format(clip))
	return result

if __name__ == "__main__":
	if sys.version_info < (3, 4):
		print('Python 3.4 or higher needed to run this script')
		sys.exit(1)

	parser = argparse.ArgumentParser(description = 'Writes the SVG charts of the decompression performance page.')
	parser.add_argument('input', help = 'directory with the zip files of the results: decomp-stats-<platform>-<version>.zip')
	parser.add_argument('-out', default = os.getcwd(), help = 'output directory for the SVG files (default: the current directory)')
	parser.add_argument('-prefix', default = 'acl_decomp', help = 'prefix of the SVG file names (default: acl_decomp)')
	args = parser.parse_args()

	if not os.path.isdir(args.input):
		print('Input directory not found: {}'.format(args.input))
		sys.exit(1)

	stats_zips = find_stats_zips(args.input)
	if len(stats_zips) == 0:
		print('Error: {} has no decomp-stats-<platform>-<version>.zip file'.format(args.input))
		sys.exit(1)

	versions = sorted(stats_zips.keys(), reverse = True)
	version = versions[0]
	baseline_version = versions[1] if len(versions) > 1 else None
	if len(versions) > 2:
		print('Warning: the script ignores the versions older than {}: {}'.format(format_version(baseline_version), ', '.join(format_version(value) for value in versions[2:])))

	platforms = []
	for platform_name in sort_platforms(stats_zips[version].keys()):
		platform = { 'header': get_platform_label(platform_name), 'medians': read_stats_zip(stats_zips[version][platform_name]) }
		if baseline_version is not None and platform_name in stats_zips[baseline_version]:
			platform['baseline_medians'] = read_stats_zip(stats_zips[baseline_version][platform_name])
		platforms.append(platform)

	if baseline_version is not None:
		for platform_name in sorted(stats_zips[baseline_version].keys()):
			if platform_name not in stats_zips[version]:
				print('Warning: {} has results for {} but not for {}, the script skips it'.format(platform_name, format_version(baseline_version), format_version(version)))

	os.makedirs(args.out, exist_ok = True)

	clips = common_clips(platforms, 'medians')
	regression_clips = [clip for clip in clips if not is_matinee_clip(clip)]
	matinee_clips = [clip for clip in clips if is_matinee_clip(clip)]

	if regression_clips:
		write_regression_charts(platforms, regression_clips, format_version(version), args.out, args.prefix)
	if matinee_clips:
		write_matinee_charts(platforms, matinee_clips, format_version(version), args.out, args.prefix)

	delta_platforms = [platform for platform in platforms if 'baseline_medians' in platform]
	if delta_platforms:
		delta_clips = [clip for clip in common_clips(delta_platforms, 'baseline_medians') if clip in clips]
		write_delta_charts(delta_platforms, delta_clips, format_version(version), format_version(baseline_version), args.out, args.prefix)

import argparse
import csv
import io
import math
import os
import shutil
import subprocess
import sys
import zipfile

# Writes SVG charts for compression performance from summary and exhaustive error data.
# Each series accepts files, directories, .zip archives, or .7z archives (streamed via bsdtar or 7z),
# as well as precomputed full_errors.csv and full_errors_top10.csv percentile files.
# The script uses only the Python standard library: no plotting package is necessary.

# Colors (light surface only: the SVG has an opaque white background to stay legible in a dark theme)
SURFACE = '#ffffff'
TEXT_PRIMARY = '#191919'
TEXT_SECONDARY = '#666666'
GRID = '#e6e6e6'
AXIS = '#b3b3b3'
ROW_SEPARATOR = '#f0f0f0'
THRESHOLD_LINE = '#888888'

SERIES_COLORS = ['#257de0', '#e08225', '#2ca02c', '#9467bd', '#ec4647']
SERIES_DASHES = [None, '6,4', '2,3', '8,3,2,3', None]

FONT_FAMILY = "system-ui, -apple-system, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif"
CHART_WIDTH = 880

SMALL_DATASET_CLIP_LIMIT = 20

# Histogram parameters for low-memory exhaustive error percentiles
HIST_BIN_SIZE = 1.0e-7
HIST_MAX_VALUE = 0.02
HIST_NUM_BINS = int(round(HIST_MAX_VALUE / HIST_BIN_SIZE))

SUMMARY_FILE_NAME = 'stats_summary.csv'
ERROR_FILE_NAME = 'stats_error.csv'
COL_COMPRESSION_RATIO = 'Compression Ratio'
COL_MAX_ERROR = 'Max Error'

########################################################################################################################
# Archive and CSV readers

def format_member_desc(archive_path, member_name):
	return '{}!{}'.format(archive_path, member_name)

def format_dash_attr(dash):
	return ' stroke-dasharray="{}"'.format(dash) if dash else ''

def find_7z_tool():
	for name in ['bsdtar', '7z', '7zz']:
		path = shutil.which(name)
		if path:
			return (name, path)
	return (None, None)

def list_7z_members(archive_path):
	tool_name, tool_path = find_7z_tool()
	if tool_path is None:
		print('Error: bsdtar or 7z is required to read {}'.format(archive_path))
		sys.exit(1)

	abs_archive = os.path.abspath(archive_path)
	if tool_name == 'bsdtar':
		result = subprocess.run([tool_path, '-tf', abs_archive], stdout = subprocess.PIPE, stderr = subprocess.PIPE, text = True)
		if result.returncode != 0:
			print('Error: failed to list {} ({})'.format(archive_path, result.stderr.strip()))
			sys.exit(1)
		return [line.strip() for line in result.stdout.splitlines() if line.strip()]

	result = subprocess.run([tool_path, 'l', '-ba', '-slt', abs_archive], stdout = subprocess.PIPE, stderr = subprocess.PIPE, text = True)
	if result.returncode != 0:
		print('Error: failed to list {} ({})'.format(archive_path, result.stderr.strip()))
		sys.exit(1)
	members = []
	for line in result.stdout.splitlines():
		if line.startswith('Path = '):
			members.append(line[7:].strip())
	return members

def open_7z_member_stream(archive_path, member_name):
	if member_name.startswith('-'):
		print('Error: invalid archive member name: {}'.format(member_name))
		sys.exit(1)
	abs_archive = os.path.abspath(archive_path)
	tool_name, tool_path = find_7z_tool()
	if tool_name == 'bsdtar':
		cmd = [tool_path, '-xOf', abs_archive, member_name]
	else:
		cmd = [tool_path, 'e', '-so', abs_archive, member_name]
	return subprocess.Popen(cmd, stdout = subprocess.PIPE, stderr = subprocess.PIPE)

def close_7z_stream(proc, archive_path, member_name):
	proc.stdout.close()
	stderr_data = proc.stderr.read().decode('utf-8', errors = 'replace').strip()
	proc.stderr.close()
	returncode = proc.wait()
	if returncode != 0:
		print('Error: failed to read {} from {} ({})'.format(member_name, archive_path, stderr_data))
		sys.exit(1)

def parse_summary_stream(text_stream, source_desc):
	reader = csv.DictReader(text_stream)
	if reader.fieldnames is None:
		print('Error: {} is empty'.format(source_desc))
		sys.exit(1)

	required = ['Clip Name', COL_COMPRESSION_RATIO, 'Clip Duration', COL_MAX_ERROR]
	for col in required:
		if col not in reader.fieldnames:
			print('Error: {} is missing column "{}"'.format(source_desc, col))
			sys.exit(1)

	clips = []
	for row in reader:
		name = row['Clip Name'].strip()
		if name.endswith('_stats'):
			name = name[:-6]
		clips.append({
			'name': name,
			'ratio': float(row[COL_COMPRESSION_RATIO]),
			'duration': float(row['Clip Duration']),
			'max_error': float(row[COL_MAX_ERROR]),
		})
	print('Read {} ({} clips)'.format(source_desc, len(clips)))
	return clips

def _read_error_histogram(byte_stream, source_desc):
	bins = [0] * HIST_NUM_BINS
	tail = []
	total = 0
	scale = 1.0 / HIST_BIN_SIZE

	it = iter(byte_stream)
	try:
		header = next(it)
	except StopIteration:
		print('Error: {} is empty'.format(source_desc))
		sys.exit(1)

	header_cols = [col.strip() for col in header.decode('utf-8', errors = 'replace').split(',')]
	if len(header_cols) < 4 or header_cols[3] != 'Error':
		print('Error: {} does not have expected Error column at index 3'.format(source_desc))
		sys.exit(1)

	for line in it:
		idx = line.rfind(b',')
		if idx < 0:
			continue
		val_bytes = line[idx + 1:].strip()
		if not val_bytes:
			continue
		val = float(val_bytes)
		total += 1
		if val < HIST_MAX_VALUE:
			bin_idx = min(max(int(val * scale), 0), HIST_NUM_BINS - 1)
			bins[bin_idx] += 1
		else:
			tail.append(val)

	if total == 0:
		print('Error: {} has no error rows'.format(source_desc))
		sys.exit(1)

	tail.sort()
	return total, bins, tail

def _resolve_percentile_indices(total, bins, tail, targets):
	needed_indices = set()
	for p in targets:
		pos = (p / 100.0) * (total - 1)
		needed_indices.add(int(math.floor(pos)))
		needed_indices.add(int(math.ceil(pos)))

	sorted_indices = sorted(needed_indices)
	index_values = {}
	next_ptr = 0
	num_needed = len(sorted_indices)
	hist_count = total - len(tail)

	cum = 0
	for bin_idx, count in enumerate(bins):
		if count == 0:
			continue
		cum += count
		val = (bin_idx + 0.5) * HIST_BIN_SIZE
		while next_ptr < num_needed and sorted_indices[next_ptr] < cum:
			index_values[sorted_indices[next_ptr]] = val
			next_ptr += 1
		if next_ptr >= num_needed:
			break

	while next_ptr < num_needed:
		idx = sorted_indices[next_ptr]
		index_values[idx] = tail[idx - hist_count]
		next_ptr += 1

	return index_values

def _evaluate_percentiles(total, index_values, targets):
	result = []
	for p in targets:
		pos = (p / 100.0) * (total - 1)
		lo = int(math.floor(pos))
		hi = int(math.ceil(pos))
		frac = pos - lo
		v_lo = index_values[lo]
		v_hi = index_values[hi]
		result.append((p, v_lo + frac * (v_hi - v_lo)))
	return result

def stream_error_percentiles(byte_stream, source_desc):
	"""Streams column 3 (Error) into a 1e-7 cm histogram up to 0.02 cm plus an exact sorted tail."""
	total, bins, tail = _read_error_histogram(byte_stream, source_desc)
	all_targets = [i * 0.1 for i in range(1001)]
	top10_targets = [90.0 + i * 0.01 for i in range(1001)]
	index_values = _resolve_percentile_indices(total, bins, tail, all_targets + top10_targets)
	print('Streamed {} ({} samples, {} tail >= {} cm)'.format(source_desc, total, len(tail), HIST_MAX_VALUE))
	return _evaluate_percentiles(total, index_values, all_targets), _evaluate_percentiles(total, index_values, top10_targets)

def read_precomputed_percentiles(csv_path, label):
	with open(csv_path, 'r', newline = '', encoding = 'utf-8') as file:
		reader = csv.reader(file)
		header = next(reader, None)
		if header is None or 'Percentile' not in header:
			print('Error: {} is not a valid precomputed percentile CSV'.format(csv_path))
			sys.exit(1)

		p_col = header.index('Percentile')
		val_col = 0
		for i, col in enumerate(header):
			if col.strip() == label:
				val_col = i
				break

		points = []
		for row in reader:
			if not row:
				continue
			points.append((float(row[p_col]), float(row[val_col])))

	if not points:
		print('Error: {} has no data rows'.format(csv_path))
		sys.exit(1)

	is_top10 = abs(points[0][0] - 90.0) < 1.0e-6
	print('Read {} ({} percentile rows, column "{}")'.format(csv_path, len(points), header[val_col].strip()))
	return is_top10, points

def classify_csv(csv_path):
	with open(csv_path, 'r', encoding = 'utf-8', errors = 'replace') as file:
		header_line = file.readline()
		first_row = file.readline()

	cols = [col.strip() for col in header_line.split(',')]
	if COL_COMPRESSION_RATIO in cols and COL_MAX_ERROR in cols:
		return 'summary'
	if len(cols) >= 4 and cols[3] == 'Error':
		return 'error'
	if 'Percentile' in cols and first_row:
		p_idx = cols.index('Percentile')
		first_cols = [col.strip() for col in first_row.split(',')]
		if p_idx < len(first_cols):
			first_p = float(first_cols[p_idx])
			return 'full_errors_top10' if abs(first_p - 90.0) < 1.0e-6 else 'full_errors'
	print('Error: unrecognized CSV format in {}'.format(csv_path))
	sys.exit(1)

def _expand_input_paths(paths):
	expanded = []
	for path in paths:
		if not os.path.exists(path):
			print('Error: input path not found: {}'.format(path))
			sys.exit(1)
		if os.path.isdir(path):
			for name in sorted(os.listdir(path)):
				child = os.path.join(path, name)
				if os.path.isfile(child) and name.lower().endswith('.csv'):
					expanded.append(child)
		else:
			expanded.append(path)
	return expanded

def _load_zip_series(path, data):
	with zipfile.ZipFile(path) as zf:
		for member in sorted(zf.namelist()):
			norm = member.replace('\\', '/')
			if norm.startswith('__MACOSX/'):
				continue
			base = os.path.basename(norm)
			if base == SUMMARY_FILE_NAME:
				with zf.open(member) as raw:
					data['clips'] = parse_summary_stream(io.TextIOWrapper(raw, encoding = 'utf-8'), format_member_desc(path, norm))
			elif base == ERROR_FILE_NAME:
				with zf.open(member) as raw:
					data['full_errors'], data['full_errors_top10'] = stream_error_percentiles(raw, format_member_desc(path, norm))

def _load_7z_series(path, data):
	for member in sorted(list_7z_members(path)):
		norm = member.replace('\\', '/')
		base = os.path.basename(norm)
		if base == SUMMARY_FILE_NAME:
			proc = open_7z_member_stream(path, member)
			data['clips'] = parse_summary_stream(io.TextIOWrapper(proc.stdout, encoding = 'utf-8'), format_member_desc(path, norm))
			close_7z_stream(proc, path, member)
		elif base == ERROR_FILE_NAME:
			proc = open_7z_member_stream(path, member)
			data['full_errors'], data['full_errors_top10'] = stream_error_percentiles(proc.stdout, format_member_desc(path, norm))
			close_7z_stream(proc, path, member)

def _load_csv_series(path, label, data):
	kind = classify_csv(path)
	if kind == 'summary':
		with open(path, 'r', newline = '', encoding = 'utf-8') as file:
			data['clips'] = parse_summary_stream(file, path)
	elif kind == 'error':
		with open(path, 'rb') as raw:
			data['full_errors'], data['full_errors_top10'] = stream_error_percentiles(raw, path)
	elif kind == 'full_errors':
		_, data['full_errors'] = read_precomputed_percentiles(path, label)
	elif kind == 'full_errors_top10':
		_, data['full_errors_top10'] = read_precomputed_percentiles(path, label)

def load_series_data(label, paths):
	data = {
		'label': label,
		'clips': None,
		'full_errors': None,
		'full_errors_top10': None,
	}

	for path in _expand_input_paths(paths):
		lower = path.lower()
		if lower.endswith('.zip'):
			_load_zip_series(path, data)
		elif lower.endswith('.7z'):
			_load_7z_series(path, data)
		elif lower.endswith('.csv'):
			_load_csv_series(path, label, data)
		else:
			print('Error: unsupported input file type: {}'.format(path))
			sys.exit(1)

	return data

########################################################################################################################
# Number and axis helpers

def format_tick(value):
	text = '{:.6g}'.format(value)
	return '0' if text == '-0' else text

def format_ratio(value):
	if value < 10.0:
		return '{:.2f}x'.format(value)
	if value < 100.0:
		return '{:.1f}x'.format(value)
	return '{:.0f}x'.format(value)

def format_error(value):
	return '{:.4f}'.format(value)

def nice_step(raw_step):
	if raw_step <= 0.0:
		return 1.0
	exponent = math.floor(math.log10(raw_step))
	base = 10.0 ** exponent
	for multiplier in [1.0, 2.0, 2.5, 5.0, 10.0]:
		if raw_step <= multiplier * base:
			return multiplier * base
	return 10.0 * base

def linear_ticks(lower, upper, max_tick_count = 7):
	if upper <= lower:
		upper = lower + 1.0
	step = nice_step((upper - lower) / max(max_tick_count - 1, 1))
	first = math.floor(lower / step + 1.0e-9) * step
	last = math.ceil(upper / step - 1.0e-9) * step
	count = int(round((last - first) / step))
	return [first + i * step for i in range(count + 1)]

def sorted_percentile(sorted_values, pct):
	n = len(sorted_values)
	pos = (pct / 100.0) * (n - 1)
	lo = int(math.floor(pos))
	hi = int(math.ceil(pos))
	frac = pos - lo
	return sorted_values[lo] + frac * (sorted_values[hi] - sorted_values[lo])

def choose_upper_bound(values_list, pct_cap = 99.0, outlier_factor = 2.5):
	"""Returns (upper_bound, true_max, is_capped) so extreme outliers do not squash the main data."""
	true_max = max(max(vals) for vals in values_list if vals)
	cap_ref = max(sorted_percentile(sorted(vals), pct_cap) for vals in values_list if vals)
	if cap_ref > 0.0 and true_max > outlier_factor * cap_ref:
		return cap_ref * 1.1, true_max, True
	return true_max * 1.04, true_max, False

def text_width(text, font_size):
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
		self.defs = []
		self.elements = []

	def add_clip_rect(self, clip_id, x, y, width, height):
		self.defs.append('<clipPath id="{}"><rect x="{:.1f}" y="{:.1f}" width="{:.1f}" height="{:.1f}"/></clipPath>'.format(clip_id, x, y, width, height))

	def add(self, element):
		self.elements.append(element)

	def text(self, x, y, text, size = 13, color = TEXT_PRIMARY, anchor = 'start', weight = None):
		weight_attr = ' font-weight="{}"'.format(weight) if weight else ''
		anchor_attr = ' text-anchor="{}"'.format(anchor) if anchor != 'start' else ''
		self.add('<text x="{:.1f}" y="{:.1f}" font-size="{}" fill="{}"{}{}>{}</text>'.format(x, y, size, color, anchor_attr, weight_attr, escape(text)))

	def rotated_text(self, x, y, text, size = 12, color = TEXT_SECONDARY):
		self.add('<text x="{:.1f}" y="{:.1f}" font-size="{}" fill="{}" text-anchor="middle" transform="rotate(-90 {:.1f} {:.1f})">{}</text>'.format(x, y, size, color, x, y, escape(text)))

	def line(self, x1, y1, x2, y2, color, width = 1.0, dash = None):
		self.add('<line x1="{:.1f}" y1="{:.1f}" x2="{:.1f}" y2="{:.1f}" stroke="{}" stroke-width="{}"{}/>'.format(x1, y1, x2, y2, color, width, format_dash_attr(dash)))

	def circle(self, x, y, radius, color, tooltip = None, opacity = None):
		opacity_attr = ' fill-opacity="{}"'.format(opacity) if opacity is not None else ''
		if tooltip:
			self.add('<circle cx="{:.1f}" cy="{:.1f}" r="{}" fill="{}"{} stroke="{}" stroke-width="1"><title>{}</title></circle>'.format(x, y, radius, color, opacity_attr, SURFACE, escape(tooltip)))
		else:
			self.add('<circle cx="{:.1f}" cy="{:.1f}" r="{}" fill="{}"{} stroke="{}" stroke-width="1"/>'.format(x, y, radius, color, opacity_attr, SURFACE))

	def write(self, file_path):
		lines = [
			'<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{1}" viewBox="0 0 {0} {1}" role="img" aria-labelledby="chart-title chart-desc">'.format(self.width, self.height),
			'<title id="chart-title">{}</title>'.format(escape(self.title)),
			'<desc id="chart-desc">{}</desc>'.format(escape(self.description)),
		]
		if self.defs:
			lines.append('<defs>')
			lines.extend(self.defs)
			lines.append('</defs>')
		lines.extend([
			'<rect width="100%" height="100%" fill="{}"/>'.format(SURFACE),
			'<g font-family="{}">'.format(escape(FONT_FAMILY)),
		])
		lines.extend(self.elements)
		lines.extend(['</g>', '</svg>'])

		with open(file_path, 'w', newline = '\n', encoding = 'utf-8') as file:
			file.write('\n'.join(lines))
			file.write('\n')

		print('Wrote {}'.format(file_path))

def add_header(doc, title, subtitle):
	doc.text(16, 28, title, size = 17, weight = '600')
	doc.text(16, 50, subtitle, size = 13, color = TEXT_SECONDARY)

def add_legend(doc, items, x_right, y):
	"""Draws a horizontal legend right-aligned at x_right."""
	cursor = x_right
	for label, color, dash, is_dot in reversed(items):
		label_w = text_width(label, 12)
		cursor -= label_w
		doc.text(cursor, y + 4, label, size = 12, color = TEXT_PRIMARY)
		cursor -= 6
		if is_dot:
			doc.add('<circle cx="{:.1f}" cy="{:.1f}" r="3.5" fill="{}"/>'.format(cursor - 4, y, color))
			cursor -= 16
		else:
			doc.add('<line x1="{:.1f}" y1="{:.1f}" x2="{:.1f}" y2="{:.1f}" stroke="{}" stroke-width="2.5"{}/>'.format(cursor - 18, y, cursor, y, color, format_dash_attr(dash)))
			cursor -= 28

def format_title(base_title, dataset_title):
	if dataset_title:
		return '{} ({})'.format(base_title, dataset_title)
	return base_title

########################################################################################################################
# Large dataset charts

def _collect_dedup_scatter_segments(points, to_x, to_y, plot_left, plot_right, plot_top, plot_bottom):
	seen = set()
	segments = []
	for xv, yv in points:
		px = to_x(xv)
		py = to_y(yv)
		if px < plot_left or px > plot_right or py < plot_top or py > plot_bottom:
			continue
		gx = round(px * 2.0) * 0.5
		gy = round(py * 2.0) * 0.5
		if (gx, gy) not in seen:
			seen.add((gx, gy))
			segments.append('M{:.1f} {:.1f}h0.01'.format(gx, gy))
	return segments

def write_scatter_chart(file_path, title, subtitle, x_label, y_label, series_points, x_ticks, y_ticks, description, threshold = None):
	plot_left = 72
	plot_right = CHART_WIDTH - 24
	plot_top = 88
	plot_bottom = 420
	height = plot_bottom + 54

	x_min, x_max = x_ticks[0], x_ticks[-1]
	y_min, y_max = y_ticks[0], y_ticks[-1]

	def to_x(v):
		return plot_left + (v - x_min) / (x_max - x_min) * (plot_right - plot_left)

	def to_y(v):
		return plot_bottom - (v - y_min) / (y_max - y_min) * (plot_bottom - plot_top)

	doc = svg_document(CHART_WIDTH, height, title, description)
	doc.add_clip_rect('plot-clip', plot_left, plot_top, plot_right - plot_left, plot_bottom - plot_top)
	add_header(doc, title, subtitle)

	legend_items = [(label, SERIES_COLORS[i % len(SERIES_COLORS)], None, True) for i, (label, _) in enumerate(series_points)]
	add_legend(doc, legend_items, plot_right, 70)

	for tick in y_ticks:
		y = to_y(tick)
		doc.line(plot_left, y, plot_right, y, GRID, 1.0)
		doc.text(plot_left - 8, y + 4, format_tick(tick), size = 12, color = TEXT_SECONDARY, anchor = 'end')

	for tick in x_ticks:
		x = to_x(tick)
		doc.line(x, plot_top, x, plot_bottom, GRID, 1.0)
		doc.text(x, plot_bottom + 18, format_tick(tick), size = 12, color = TEXT_SECONDARY, anchor = 'middle')

	if threshold is not None and x_min < threshold < x_max:
		tx = to_x(threshold)
		doc.line(tx, plot_top, tx, plot_bottom, THRESHOLD_LINE, 1.0, dash = '4,3')

	doc.line(plot_left, plot_bottom, plot_right, plot_bottom, AXIS, 1.0)
	doc.line(plot_left, plot_top, plot_left, plot_bottom, AXIS, 1.0)

	doc.text((plot_left + plot_right) * 0.5, plot_bottom + 40, x_label, size = 12, color = TEXT_SECONDARY, anchor = 'middle')
	doc.rotated_text(20, (plot_top + plot_bottom) * 0.5, y_label)

	# Draw baseline series first so the primary series sits on top; deduplicate points on a 0.5 px grid
	for idx in range(len(series_points) - 1, -1, -1):
		_, points = series_points[idx]
		color = SERIES_COLORS[idx % len(SERIES_COLORS)]
		segments = _collect_dedup_scatter_segments(points, to_x, to_y, plot_left, plot_right, plot_top, plot_bottom)
		if segments:
			doc.add('<path d="{}" stroke="{}" stroke-width="2.5" stroke-linecap="round" fill="none" opacity="0.75" clip-path="url(#plot-clip)"/>'.format(''.join(segments), color))

	doc.write(file_path)

def write_line_chart(file_path, title, subtitle, x_label, y_label, series_lines, x_ticks, y_ticks, description, threshold = None, show_legend = True):
	plot_left = 72
	plot_right = CHART_WIDTH - 24
	plot_top = 88 if show_legend else 76
	plot_bottom = 420
	height = plot_bottom + 54

	x_min, x_max = x_ticks[0], x_ticks[-1]
	y_min, y_max = y_ticks[0], y_ticks[-1]

	def to_x(v):
		return plot_left + (v - x_min) / (x_max - x_min) * (plot_right - plot_left)

	def to_y(v):
		return plot_bottom - (v - y_min) / (y_max - y_min) * (plot_bottom - plot_top)

	doc = svg_document(CHART_WIDTH, height, title, description)
	doc.add_clip_rect('plot-clip', plot_left, plot_top, plot_right - plot_left, plot_bottom - plot_top)
	add_header(doc, title, subtitle)

	if show_legend:
		legend_items = [(label, SERIES_COLORS[i % len(SERIES_COLORS)], SERIES_DASHES[i % len(SERIES_DASHES)], False) for i, (label, _) in enumerate(series_lines)]
		add_legend(doc, legend_items, plot_right, 70)

	for tick in y_ticks:
		y = to_y(tick)
		doc.line(plot_left, y, plot_right, y, GRID, 1.0)
		doc.text(plot_left - 8, y + 4, format_tick(tick), size = 12, color = TEXT_SECONDARY, anchor = 'end')

	for tick in x_ticks:
		x = to_x(tick)
		doc.line(x, plot_top, x, plot_bottom, GRID, 1.0)
		doc.text(x, plot_bottom + 18, '{}%'.format(format_tick(tick)), size = 12, color = TEXT_SECONDARY, anchor = 'middle')

	if threshold is not None and y_min < threshold < y_max:
		ty = to_y(threshold)
		doc.line(plot_left, ty, plot_right, ty, THRESHOLD_LINE, 1.0, dash = '4,3')

	doc.line(plot_left, plot_bottom, plot_right, plot_bottom, AXIS, 1.0)
	doc.line(plot_left, plot_top, plot_left, plot_bottom, AXIS, 1.0)

	doc.text((plot_left + plot_right) * 0.5, plot_bottom + 40, x_label, size = 12, color = TEXT_SECONDARY, anchor = 'middle')
	doc.rotated_text(20, (plot_top + plot_bottom) * 0.5, y_label)

	for idx in range(len(series_lines) - 1, -1, -1):
		_, points = series_lines[idx]
		color = SERIES_COLORS[idx % len(SERIES_COLORS)]
		dash = SERIES_DASHES[idx % len(SERIES_DASHES)]
		coords = ['{:.1f},{:.1f}'.format(to_x(xv), to_y(yv)) for xv, yv in points]
		doc.add('<polyline points="{}" fill="none" stroke="{}" stroke-width="2.0"{} stroke-linejoin="round" clip-path="url(#plot-clip)"/>'.format(' '.join(coords), color, format_dash_attr(dash)))

	doc.write(file_path)

########################################################################################################################
# Small dataset charts

def write_clip_comparison_chart(file_path, title, subtitle, axis_title, groups, series_labels, value_to_text, tooltip_fmt, description, threshold = None):
	"""One group of rows per clip, one row per series, linear scale."""
	row_height = 22
	group_gap = 12
	dot_radius = 5

	clip_label_width = max(text_width(clip, 13) for clip, _ in groups) + 24
	series_label_width = max(text_width(label, 12) for label in series_labels) + 20
	plot_left = 16 + clip_label_width + series_label_width
	plot_right = CHART_WIDTH - 80
	plot_top = 78
	group_height = row_height * len(series_labels)
	plot_bottom = plot_top + len(groups) * group_height + (len(groups) - 1) * group_gap + 8
	height = plot_bottom + 62

	all_values = [val for _, values in groups for val in values]
	axis_max = max(all_values) * 1.08
	ticks = linear_ticks(0.0, axis_max, 7)
	x_min, x_max = ticks[0], ticks[-1]

	def to_x(v):
		return plot_left + (v - x_min) / (x_max - x_min) * (plot_right - plot_left)

	doc = svg_document(CHART_WIDTH, height, title, description)
	add_header(doc, title, subtitle)

	for tick in ticks:
		x = to_x(tick)
		doc.line(x, plot_top - 4, x, plot_bottom, GRID, 1.0)
		doc.text(x, plot_bottom + 18, format_tick(tick), size = 12, color = TEXT_SECONDARY, anchor = 'middle')

	if threshold is not None and x_min < threshold < x_max:
		tx = to_x(threshold)
		doc.line(tx, plot_top - 4, tx, plot_bottom, THRESHOLD_LINE, 1.0, dash = '4,3')

	doc.line(plot_left, plot_bottom, plot_right, plot_bottom, AXIS, 1.0)
	doc.text((plot_left + plot_right) * 0.5, plot_bottom + 40, axis_title, size = 12, color = TEXT_SECONDARY, anchor = 'middle')

	for group_index, (clip, values) in enumerate(groups):
		group_top = plot_top + group_index * (group_height + group_gap)
		if group_index > 0:
			separator_y = group_top - group_gap * 0.5
			doc.line(16, separator_y, CHART_WIDTH - 16, separator_y, ROW_SEPARATOR, 1.0)

		doc.text(16, group_top + group_height * 0.5 + 4.5, clip, size = 13, weight = '600')

		for row_index, (label, value) in enumerate(zip(series_labels, values)):
			center_y = group_top + row_index * row_height + row_height * 0.5
			x = to_x(value)
			color = SERIES_COLORS[row_index % len(SERIES_COLORS)]
			doc.text(plot_left - 12, center_y + 4, label, size = 12, color = TEXT_SECONDARY, anchor = 'end')
			doc.line(plot_left, center_y, x, center_y, GRID, 1.0)
			doc.circle(x, center_y, dot_radius, color, tooltip = tooltip_fmt.format(clip, label, value_to_text(value)))
			doc.text(x + dot_radius + 5, center_y + 4, value_to_text(value), size = 12)

	doc.write(file_path)

########################################################################################################################
# Chart generation drivers

def sample_sorted_percentiles(values, num_samples = 501):
	s = sorted(values)
	return [(i * 100.0 / (num_samples - 1), sorted_percentile(s, i * 100.0 / (num_samples - 1))) for i in range(num_samples)]

def generate_summary_charts(series_list, output_dir, prefix, dataset_title, threshold):
	summary_series = [s for s in series_list if s['clips'] is not None]
	if not summary_series:
		return

	num_clips = len(summary_series[0]['clips'])
	if num_clips <= SMALL_DATASET_CLIP_LIMIT:
		series_labels = [s['label'] for s in summary_series]
		clip_names = [c['name'] for c in summary_series[0]['clips']]
		clip_maps = [{c['name']: c for c in s['clips']} for s in summary_series]

		ratio_groups = [(name, [m[name]['ratio'] for m in clip_maps]) for name in clip_names]
		title = format_title('Compression ratio per clip', dataset_title)
		subtitle = 'Each dot is one clip ({} clips). Higher is better.'.format(num_clips)
		write_clip_comparison_chart(
			os.path.join(output_dir, '{}_compression_ratio.svg'.format(prefix)),
			title, subtitle, 'Compression ratio (x), higher is better',
			ratio_groups, series_labels, format_ratio, '{} ({}): {}',
			'{}: compression ratio for each clip.'.format(title),
		)

		err_groups = [(name, [m[name]['max_error'] for m in clip_maps]) for name in clip_names]
		title = format_title('Max error per clip', dataset_title)
		subtitle = 'Each dot is one clip ({} clips). Error threshold: {} cm. Lower is better.'.format(num_clips, format_tick(threshold))
		write_clip_comparison_chart(
			os.path.join(output_dir, '{}_max_error.svg'.format(prefix)),
			title, subtitle, 'Max error (cm), lower is better',
			err_groups, series_labels, lambda v: '{} cm'.format(format_error(v)), '{} ({}): {}',
			'{}: max error for each clip.'.format(title),
			threshold = threshold,
		)
		return

	# Large dataset: 4 summary charts
	all_ratios = [[c['ratio'] for c in s['clips']] for s in summary_series]
	all_errors = [[c['max_error'] for c in s['clips']] for s in summary_series]

	ratio_bound, ratio_true_max, ratio_capped = choose_upper_bound(all_ratios, pct_cap = 99.0, outlier_factor = 2.5)
	err_bound, err_true_max, err_capped = choose_upper_bound(all_errors, pct_cap = 99.5, outlier_factor = 2.5)

	ratio_ticks = linear_ticks(0.0, ratio_bound, 8)
	err_ticks = linear_ticks(0.0, err_bound, 8)

	# 1. Scatter: compression ratio vs max error
	scatter_data = [(s['label'], [(c['max_error'], c['ratio']) for c in s['clips']]) for s in summary_series]
	cap_notes = []
	if err_capped:
		cap_notes.append('X-axis capped at {} cm (outliers reach {:.2f} cm)'.format(format_tick(err_ticks[-1]), err_true_max))
	if ratio_capped:
		cap_notes.append('Y-axis capped at {}x (outliers reach {:.0f}x)'.format(format_tick(ratio_ticks[-1]), ratio_true_max))
	subtitle = 'Each dot is one clip ({} clips).'.format(num_clips)
	if cap_notes:
		subtitle += ' ' + '; '.join(cap_notes) + '.'
	title = format_title('Compression ratio vs max error per clip', dataset_title)
	write_scatter_chart(
		os.path.join(output_dir, '{}_compression_ratio_vs_max_error.svg'.format(prefix)),
		title, subtitle, 'Max error (cm)', 'Compression ratio (x)',
		scatter_data, err_ticks, ratio_ticks,
		'{}: compression ratio and max error of each clip.'.format(title),
		threshold = threshold,
	)

	# 2. Compression ratio distribution
	ratio_lines = [(s['label'], sample_sorted_percentiles([c['ratio'] for c in s['clips']])) for s in summary_series]
	pct_ticks = [0.0, 20.0, 40.0, 60.0, 80.0, 100.0]
	title = format_title('Distribution of compression ratio per clip', dataset_title)
	subtitle = 'Sorted clips by percentile ({} clips). Higher is better.'.format(num_clips)
	if ratio_capped:
		subtitle += ' Y-axis capped at {}x (outliers reach {:.0f}x).'.format(format_tick(ratio_ticks[-1]), ratio_true_max)
	write_line_chart(
		os.path.join(output_dir, '{}_compression_ratio_distribution.svg'.format(prefix)),
		title, subtitle, 'Percentile', 'Compression ratio (x)',
		ratio_lines, pct_ticks, ratio_ticks,
		'{}: sorted compression ratio across clips.'.format(title),
	)

	# 3. Max error distribution
	err_lines = [(s['label'], sample_sorted_percentiles([c['max_error'] for c in s['clips']])) for s in summary_series]
	title = format_title('Distribution of max error per clip', dataset_title)
	subtitle = 'Sorted clips by percentile ({} clips). Lower is better.'.format(num_clips)
	if err_capped:
		subtitle += ' Y-axis capped at {} cm (outliers reach {:.2f} cm).'.format(format_tick(err_ticks[-1]), err_true_max)
	write_line_chart(
		os.path.join(output_dir, '{}_max_error_distribution.svg'.format(prefix)),
		title, subtitle, 'Percentile', 'Max error (cm)',
		err_lines, pct_ticks, err_ticks,
		'{}: sorted max error across clips.'.format(title),
		threshold = threshold,
	)

	# 4. Clip durations (single series)
	durations = [c['duration'] for c in summary_series[0]['clips']]
	dur_ticks = linear_ticks(0.0, max(durations) * 1.03, 8)
	dur_lines = [(summary_series[0]['label'], sample_sorted_percentiles(durations))]
	title = format_title('Distribution of clip durations', dataset_title)
	subtitle = 'Sorted clips by percentile ({} clips).'.format(num_clips)
	write_line_chart(
		os.path.join(output_dir, '{}_clip_durations.svg'.format(prefix)),
		title, subtitle, 'Percentile', 'Duration (seconds)',
		dur_lines, pct_ticks, dur_ticks,
		'{}: sorted clip durations.'.format(title),
		show_legend = False,
	)

def generate_exhaustive_error_charts(series_list, output_dir, prefix, dataset_title, threshold):
	full_series = [(s['label'], s['full_errors']) for s in series_list if s['full_errors'] is not None]
	if full_series:
		all_vals = [[v for _, v in pts] for _, pts in full_series]
		# Compare p99.9 against true max (p100) to avoid squashing the curve on rare outliers
		true_max = max(vals[-1] for vals in all_vals)
		p999 = max(vals[min(999, len(vals) - 1)] for vals in all_vals)
		capped = p999 > 0.0 and true_max > 3.0 * p999
		upper = max(p999 * 1.15, threshold * 2.0) if capped else true_max * 1.05
		y_ticks = linear_ticks(0.0, upper, 8)
		x_ticks = [0.0, 20.0, 40.0, 60.0, 80.0, 100.0]

		title = format_title('Distribution of error for every bone at every keyframe', dataset_title)
		subtitle = 'Error percentiles from 0% to 100% (0.1% step). Lower is better.'
		if capped:
			subtitle += ' Y-axis capped at {} cm (max reaches {:.2f} cm).'.format(format_tick(y_ticks[-1]), true_max)
		write_line_chart(
			os.path.join(output_dir, '{}_exhaustive_error.svg'.format(prefix)),
			title, subtitle, 'Percentile', 'Error (cm)',
			full_series, x_ticks, y_ticks,
			'{}: exhaustive error percentiles across all bones and keyframes.'.format(title),
			threshold = threshold,
		)

	top10_series = [(s['label'], s['full_errors_top10']) for s in series_list if s['full_errors_top10'] is not None]
	if top10_series:
		all_vals = [[v for _, v in pts] for _, pts in top10_series]
		true_max = max(vals[-1] for vals in all_vals)
		p999 = max(vals[min(990, len(vals) - 1)] for vals in all_vals)
		capped = p999 > 0.0 and true_max > 3.0 * p999
		upper = max(p999 * 1.15, threshold * 2.0) if capped else true_max * 1.05
		y_ticks = linear_ticks(0.0, upper, 8)
		x_ticks = [90.0, 92.0, 94.0, 96.0, 98.0, 100.0]

		title = format_title('Distribution of error for every bone at every keyframe (top 10%)', dataset_title)
		subtitle = 'Error percentiles from 90% to 100% (0.01% step). Lower is better.'
		if capped:
			subtitle += ' Y-axis capped at {} cm (max reaches {:.2f} cm).'.format(format_tick(y_ticks[-1]), true_max)
		write_line_chart(
			os.path.join(output_dir, '{}_exhaustive_error_top_10.svg'.format(prefix)),
			title, subtitle, 'Percentile', 'Error (cm)',
			top10_series, x_ticks, y_ticks,
			'{}: exhaustive error percentiles for the top 10% of samples.'.format(title),
			threshold = threshold,
		)

if __name__ == '__main__':
	if sys.version_info < (3, 4):
		print('Python 3.4 or higher needed to run this script')
		sys.exit(1)

	parser = argparse.ArgumentParser(description = 'Writes SVG charts for compression performance from summary and exhaustive error data.')
	parser.add_argument('-s', '--series', nargs = '+', action = 'append', required = True, metavar = ('LABEL', 'PATH'),
		help = 'one series: label followed by one or more summary/error files, directories, .zip, or .7z archives')
	parser.add_argument('-out', '--out', default = os.getcwd(), help = 'output directory for the SVG files (default: the current directory)')
	parser.add_argument('-prefix', '--prefix', default = 'acl_comp', help = 'prefix of the SVG file names (default: acl_comp)')
	parser.add_argument('-title', '--title', default = None, help = 'optional dataset name appended to chart titles')
	parser.add_argument('-threshold', '--threshold', type = float, default = 0.01, help = 'error threshold in cm for reference lines (default: 0.01)')
	args = parser.parse_args()

	series_list = []
	for entry in args.series:
		if len(entry) < 2:
			print('Error: --series requires a label and at least one input path')
			sys.exit(1)
		series_list.append(load_series_data(entry[0], entry[1:]))

	os.makedirs(args.out, exist_ok = True)
	generate_summary_charts(series_list, args.out, args.prefix, args.title, args.threshold)
	generate_exhaustive_error_charts(series_list, args.out, args.prefix, args.title, args.threshold)

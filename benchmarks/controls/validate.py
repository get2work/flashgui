"""Structural and measured-frame checks for p01-ab-control 1; no timing estimates."""

import csv


columns = (
	'block phase stats_on delay_on scene_frame begin_index t_begin t_recording t_recorded t_present_entry '
	't_present_return t_end present_hr allocs alloc_bytes has_stats st_frame_id st_cpu_ns st_record_ns st_submit_ns '
	'st_end_ns st_gpu_wait_ns st_present_ns st_instances st_commands st_draw_calls st_drawn_instances st_texture_binds '
	'st_scissor_sets st_pipeline_binds st_upload_bytes st_buffer_growths st_dropped_instances st_gpu_valid '
	'st_gpu_frame_id st_gpu_ns st_gpu_missing st_submitted st_presented raw_valid raw_frame_id raw_start raw_end '
	'raw_frequency raw_disjoint'
).split()


def present_stall(out, job):
	# Even a truncated exit-4 run may have usable rows. Never filter by frame phase.
	with (out / (job['run'] + '_meta.csv')).open(encoding='utf-8', newline='') as file:
		frequency = next((int(row[1]) for row in csv.reader(file) if len(row) == 2 and row[0] == 'qpc_frequency'), 0)
	if frequency <= 0:
		raise ValueError('missing clock frequency')
	with (out / (job['run'] + '_ticks.csv')).open(encoding='ascii', newline='') as file:
		rows = csv.reader(file)
		if next(rows, None) != columns:
			raise ValueError('wrong ticks header')
		for index, row in enumerate(rows, 1):
			if len(row) < 11:
				continue
			try:
				duration = int(row[10]) - int(row[9])
			except ValueError:
				continue
			if duration * 10 >= frequency:
				return dict(frame=index, phase=row[1], ticks=duration, frequency=frequency)
	return None


loop_s = 120
watchdog_s = 180
buffers = 4
dx11_query_slots = 8
qpc_hz = 10000000  # the frozen positive controls assume 100 ns ticks
ns_per_tick = 1000000000 // qpc_hz
uint64_max = 2**64 - 1


def check_clock(meta, delay):
	reads = int(meta.get('qpc_reads_total_ticks', -1))
	zero = int(meta.get('qpc_reads_with_zero_advance', -1))
	if not 0 <= zero < 1000000 or reads < 1000000 - zero:
		raise ValueError('inconsistent clock calibration')
	calibration = 0
	if delay:
		low, median, high, calibration = (int(meta.get(f'delay_calibration_{key}_ticks', -1))
			for key in ('min', 'median', 'max', 'total'))
		if (meta.get('delay_calibration_waits') != '2001' or not delay <= low <= median <= high
				or not 1000*low + 1000*median + high <= calibration <= low + 1000*median + 1000*high):
			raise ValueError('missing or inconsistent delay calibration')
	loop = int(meta.get('loop_elapsed_ticks', -1))
	wait = int(meta.get('final_wait_elapsed_ticks', -1))
	if not 0 < loop < loop_s*qpc_hz or wait < 0 or reads + calibration + loop + wait >= watchdog_s*qpc_hz:
		raise ValueError('invalid elapsed interval')
	return loop


def check_raw(row, index, backend, delivered, counters, loop):
	# The snapshot belongs to this begin; the probe and GPU result must name the same older begin.
	if (row[12] != '0' or row[15:17] != ['1', str(index)] or row[36:39] != ['0', '1', '1'] or row[39] != row[33]
			or row[44] != '0' or row[39] not in ('0', '1')):
		raise ValueError(f'invalid raw sample flags at {index}')
	# All tick frames submit and present: DX11 polls one FIFO head, DX12 reuses the same slot every four begins.
	valid = row[39] == '1'
	if backend == 'dx11':
		if index - len(delivered) - valid > dx11_query_slots:
			raise ValueError(f'raw sample FIFO overflow at {index}')
	elif valid != (index > buffers):
		raise ValueError(f'invalid raw sample ring delivery at {index}')
	if not valid:
		if row[34:36] != ['0', '0'] or row[40:44] != ['0']*4:
			raise ValueError(f'unflagged raw sample at {index}')
		return
	source, start, end, hz = map(int, row[40:44])
	expected = len(delivered) + 1 if backend == 'dx11' else index - buffers
	if source != expected:
		raise ValueError(f'invalid raw sample order or missing measured raw samples at {index}')
	if (not 0 < source < index or source in delivered or row[34] != row[40]
			or not 0 <= start <= end <= uint64_max or not 0 < hz <= uint64_max
			or counters.setdefault(('gpu_hz', backend), hz) != hz):
		raise ValueError(f'invalid raw sample at {index}')
	# Match resolve_gpu_sample, including its intermediate overflow guard. No floating point.
	seconds, remainder = divmod(end - start, hz)
	numerator = remainder * 1000000000
	ns = seconds * 1000000000 + numerator // hz
	if numerator > uint64_max or ns > loop*ns_per_tick or int(row[35]) != ns:
		raise ValueError(f'inconsistent raw sample duration at {index}')
	delivered.add(source)


def validate(out, job, revision, counters):
	raw = job['arm'].startswith('ticks_')
	expected = dict(format='p01-ab-control 1', run=job['run'], revision=revision, backend=job['backend'],
		workload=job['workload'], seed=42, count=20000 if job['workload'] == 'quads_large' else 0,
		stats_pattern=job['stats'], delay_pattern=job['delay'], delay_ticks_requested=job['delay_ticks'],
		warmup_frames=120, measured_frames_per_block=500, blocks=4, settle_frames=16, drain_frames=16,
		max_seconds=loop_s, buffers_requested=buffers, width=800, height=600, raw_gpu_capture=int(raw),
		clock='QueryPerformanceCounter, raw ticks', qpc_frequency=qpc_hz, qpc_frequency_hz=qpc_hz,
		steady_clock_ns_per_qpc_tick=ns_per_tick, steady_clock_samples_not_a_tick_multiple=0,
		steady_clock_samples_outside_bracketing_qpc_reads=0,
		build_configuration='Release', steady_clock_samples=100000, qpc_reads=1000000,
		window_start_visible=0, window_end_visible=0, vsync='off, set_vsync(false)', frames_run=2248, measured_frames=2000, measured_frames_without_s_ok_present=0,
		measured_frames_allocating=0, truncated_by_time_limit=0, device_lost=0)
	with (out / (job['run'] + '_meta.csv')).open(encoding='utf-8', newline='') as file:
		rows = csv.reader(file, strict=True)
		if next(rows, None) != ['key', 'value']:
			raise ValueError('wrong meta header')
		meta = {}
		for key, value in rows:
			if key in meta:
				raise ValueError('duplicate meta key')
			meta[key] = value
	for key, value in expected.items():
		if meta.get(key) != str(value):
			raise ValueError(f'missing or inconsistent {key}')
	loop = check_clock(meta, job['delay_ticks'])
	instances, draws, clips = {'test_card': (313, 9, 4), 'quads_large': (20000, 1, 1)}[job['workload']]
	# DX12 also sets a full-target scissor at begin. Both paths upload 76 bytes per instance.
	geometry = [instances, draws, draws, instances, draws, clips + (job['backend'] == 'dx12'), 1, instances*76, 0, 0]

	with (out / (job['run'] + '_ticks.csv')).open(encoding='ascii', newline='') as file:
		rows = csv.reader(file, strict=True)
		if next(rows, None) != columns:
			raise ValueError('wrong ticks header')
		measured = set()
		delivered = set()
		previous = 0
		for i in range(2248):
			row = next(rows, [])
			if len(row) != len(columns):
				raise ValueError(f'incomplete frame {i+1}')
			block, scene = (0, i) if i < 120 else divmod(i - 120, 532)
			phase = 'warmup' if i < 120 else 'settle' if scene < 16 else 'measure' if scene < 516 else 'drain'
			stats = '1' if i < 60 else job['stats'][block]
			delay = '0' if i < 120 else job['delay'][block]
			if row[:6] != [str(block), phase, stats, delay, str(scene), str(i + 1)]:
				raise ValueError(f'wrong frame sequence at {i+1}')
			values = list(map(int, row[6:]))
			clock = values[:6]
			if not i:
				first = clock[0]
			if (first <= 0 or clock[0] < previous or clock != sorted(clock) or clock[-1] >= 2**63
					or clock[-1] - first > loop or (delay == '1' and clock[3] - clock[2] < job['delay_ticks'])):
				raise ValueError(f'invalid timing at {i+1}')
			previous = clock[-1]
			if raw:
				check_raw(row, i+1, job['backend'], delivered, counters, loop)
			elif any(values[33:]):
				raise ValueError(f'unexpected raw sample at {i+1}')
			if phase != 'measure':
				continue
			measured.add(i + 1)
			if row[12:16] != ['0', '0', '0', stats]:
				raise ValueError(f'invalid timing, Present, allocation or statistics at {i+1}')
			if stats == '1':
				if row[16] != row[5] or row[37:39] != ['1', '1']:
					raise ValueError(f'invalid snapshot at {i+1}')
				if values[17:27] != geometry:
					raise ValueError(f'counter mismatch at {i+1}')
				cpu, record, submit, end, wait, present = values[11:17]
				if (not 0 <= record + submit + end <= cpu <= (clock[-1] - clock[0])*ns_per_tick
						or not (clock[4] - clock[3])*ns_per_tick <= present <= end or not 0 <= wait <= cpu
						or record < (clock[2] - clock[1])*ns_per_tick or submit < 0):
					raise ValueError(f'invalid snapshot timing at {i+1}')
		if next(rows, None) is not None:
			raise ValueError('unexpected extra rows')
		if raw and not measured.issubset(delivered):
			raise ValueError('missing measured raw samples')

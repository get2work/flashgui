"""Exact candidate transcripts, excluding the launcher-checked WARP banner."""

import re


terminal = ('allocator_reset', 'list_reset', 'normal_close', 'cleanup_close')
startup = {
	'startup_vb': (1, 'allocator_reset', 'record the quad upload'),
	'startup_ib': (2, 'normal_close', 'upload the quad geometry'),
	'startup_white': (3, 'list_reset', 'create the white texture'),
	'startup_transparent': (4, 'cleanup_close', 'create the transparent texture'),
}
cases = ('healthy', 'update_only', *terminal, *startup)


def matches(case, lines):
	_, expected = transcript(case)
	if len(lines) != len(expected):
		return False
	addresses = {}
	for line, record in zip(lines, expected):
		if '@' not in record:
			if line != record:
				return False
			continue
		match = re.fullmatch(re.sub(r'@\w+', '([0-9A-F]{16})', re.escape(record)), line)
		if not match:
			return False
		for name, value in zip(re.findall(r'@(\w+)', record), match.groups()):
			if not int(value, 16) or addresses.setdefault(name, value) != value:
				return False
	# The host survives both epochs. The old pair is retained through new construction;
	# other backend addresses can be recycled after detach.
	for epoch in ('e1_', 'e2_'):
		live = [v for k, v in addresses.items() if k in ('queue', 'host', 'proof') or k.startswith(epoch)]
		if len(set(live)) != len(live):
			return False
	pairs = [v for k, v in addresses.items() if k.endswith(('_allocator', '_list'))]
	return len(set(pairs)) == len(pairs)


def transcript(case):
	if case not in cases:
		raise ValueError('invalid case')
	lines = []
	add = lines.append
	epoch, width = 1, 96
	marker = hosts = frames = uploads = 0

	def pair():
		return f'allocator=@e{epoch}_allocator list=@e{epoch}_list'

	def proof(site):
		nonlocal marker
		marker += 1
		add(f'proof after={site} queue=@queue fence=@proof Signal=S_OK reread={marker} device=S_OK')

	def signal(kind):
		nonlocal hosts, frames, uploads
		proof('Signal')
		if kind == 'host':
			hosts += 1
			add(f'host Signal=S_OK fence=@host completed={hosts}')
		elif kind == 'frame':
			frames += 1
			add(f'frame Signal=S_OK fence=@e{epoch}_frame completed={frames}')
		else:
			uploads += 1
			add(f'{kind} Signal=S_OK fence=@e{epoch}_upload completed={uploads}')
			add(f'wait completed={uploads}')

	def diagnostic(site):
		detail = {
			'allocator_reset': 'reset the upload allocator', 'list_reset': 'reset the upload list',
			'normal_close': 'close the upload list', 'cleanup_close': 'close the upload list during cleanup',
		}
		hr = '0x80070057' if site == 'cleanup_close' else '0x80004005'
		prefix = f'before diagnostic latch=sticky stage={site} hr={hr} [flashgui] DX12: '
		if site == 'update_only':
			prefix = 'before diagnostic latch=none stage=none hr=0x00000000 [flashgui] DX12: '
		else:
			add(prefix + f'failed to {detail[site]}, HRESULT: {hr}')
		if site in ('cleanup_close', 'update_only'):
			add(prefix + 'texture update returned zero')

	def upload(site=None):
		n = uploads + 1
		inject = f'INJECT case={case} upload={n} {pair()}'
		add(f'prepare ordinal={n} slot={n - 3 if n > 2 else 4294967295}')
		for obj in ('allocator', 'list'):
			if site == obj + '_reset':
				add(inject)
				add(f'{obj} Reset=not_called shown=E_FAIL')
				diagnostic(site)
				return
			add(f'{obj} Reset=S_OK')
		if site in ('cleanup_close', 'update_only'):
			add(inject)
			add('UpdateSubresources=not_called shown=0')
			add('cleanup Close=S_OK shown=' + ('E_INVALIDARG' if site == 'cleanup_close' else 'S_OK'))
			diagnostic(site)
			return
		add('UpdateSubresources=nonzero' if n > 2 else 'CopyBufferRegion=returned')
		if site == 'normal_close':
			add(inject)
			add('normal Close=S_OK shown=E_FAIL')
			diagnostic(site)
			return
		add('normal Close=S_OK shown=S_OK')
		proof('upload')
		signal('upload')
		if n > 2:
			add(f'SRV and texture slot={n - 3} resource=@e{epoch}_texture{n - 3}')

	def issue(kind):
		proof(kind)
		signal(kind)

	def readback(draws):
		issue('host')
		add(f'readback exact={width}x64 draws={draws} debug=clean')

	def attach(count):
		add(f'epoch={epoch} construction Close=S_OK {pair()}')
		add(f'binding {pair()} upload=@e{epoch}_upload heap=@e{epoch}_heap')
		add('[Shader Loader] Bytecode loaded: VS=6536B PS=6592B')
		for _ in range(count):
			upload()
		if count == 5:
			issue('host')
			issue('frame')
			readback(1)

	def open_frame(n):
		if n != 5:
			issue('host')
		add(f'open attempt={n} stats={int(n != 2)} input=1')

	def drain(n):
		if n != 3:
			issue('frame')
		add(f'drain attempt={n} discard={int(n == 3)} input=0')
		readback(int(n != 3))

	def retry(kind='image', frees=0):
		add(f'stopped request={kind} slot={3 - frees} frees={frees}')

	def atlas(frees):
		add(f'atlas maps=staged frees={frees}')
		retry('font', frees)
		add('[flashgui] Failed to build font atlas for Verdana w=400 s=0 sz=16: no texture, retried once a texture is freed')
		add(f'atlas maps=rolled_back frees={frees}')
		add('font handle=empty cached=0 live=0 pending=0')

	if case in startup:
		n, site, reason = startup[case]
		proof('startup')
		attach(n - 1)
		upload(site)
		signal('flush')
		add(f'[flashgui] Initialization failed: Failed to {reason}')
		add(f'startup rejected ordinal={n} published=0')
	else:
		attach(5)
		proof('preflight')
		add(f'armed case={case} DIRECT upload=5 frame=1 host=2 live=1 free_slot=3')
		if case == 'healthy':
			add('[flashgui] create_texture: invalid size 0x1 or no pixels')
			add('validation rejected pair=healthy')
		elif case in terminal:
			open_frame(2)
		upload(case)
		add('throwing cerr intact reports=' + ('0' if case == 'healthy' else '2' if case == 'cleanup_close' else '1'))
		if case != 'healthy':
			add('rejected handle=empty candidate=unchanged live=1 pending=0 executed=0 signal=0 wait=0 srv=0 texture=0')
		if case in terminal:
			retry()
			drain(2)
			signal('flush')
			add('active epoch=1 unchanged')
			retry()
			atlas(0)
			add('font handle=empty cached=1 live=0 pending=0')
			open_frame(3)
			retry()
			drain(3)
			open_frame(4)
			retry()
			open_frame(5)
			readback(0)
			drain(5)
			signal('flush')
			signal('host')
			width = 112
			signal('flush')
			retry()
			open_frame(6)
			drain(6)
			signal('flush')
			retry(frees=1)
			atlas(1)
			signal('flush')
			signal('flush')
		else:
			if case == 'update_only':
				upload()
			issue('host')
			issue('frame')
			readback(2)

	if case in startup or case in terminal:
		proof('detach')
		epoch, uploads, frames = 2, 0, 0
		attach(5)
	signal('flush')
	signal('flush')
	signal('host')
	result = 'epoch=2 fresh_image=1' if epoch == 2 else 'live=2 draws=2'
	add(f'UPLOAD case={case} result=verified {result} teardown=clean')
	add(f'PASS {case}')
	add('Total: 1, passed: 1, failed: 0, skipped: 0')
	return 0, lines

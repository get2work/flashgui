"""What a safe implementation must show in each case, written from the design and not from a run.

Slice 1a of docs/dx12_completion_design.md has two steps. A case belongs to the step whose matrix asks for it. Where the
right result differs between them, the entry depends on `step`. Where the design leaves a choice, the entry lists every
accepted value. `today` is the expected disposition of the pinned library.
"""

from dataclasses import dataclass, field


banner = 'DX12 standalone Microsoft Basic Render Driver D3D layer=1 DXGI layer=1'
shaders = '[Shader Loader] Bytecode loaded: VS=6536B PS=6592B'
kinds = ('device', 'queue', 'chain', 'allocator', 'list', 'fence', 'heap', 'root', 'pso', 'texture', 'buffer', 'upload', 'query',
	'readback', 'backbuffer')
quiet = 'signals:0,waits:0,registrations:0,executes:0,presents:0'
entries = 8


def inventory(contexts=1, textures=1, **more):
	"""Everything `contexts` contexts with two buffers own, plus `textures` images in total. Device and root signature are
	one native object for all contexts on an adapter."""
	if not contexts:
		return 'none'
	count = dict(device=1, queue=contexts, chain=contexts, allocator=3 * contexts, list=3 * contexts, fence=3 * contexts,
		heap=2 * contexts, root=1, pso=contexts, texture=2 * contexts + textures, buffer=2 * contexts, upload=2 * contexts,
		backbuffer=2 * contexts)
	for kind, value in more.items():
		count[kind] = count.get(kind, 0) + value
	return ','.join(f'{kind}:{count[kind]}' for kind in kinds if count.get(kind))


@dataclass(frozen=True)
class s_state:
	"""One STATE line. A tuple lists accepted values, None is not judged."""
	at: str
	kept: object = 'none'
	events: object = 0
	windows: object = 0
	visible: object = 0
	live: int = 0 # contexts still open
	retained: int = 0 # contexts gone, inventory kept
	more: dict = field(default_factory=dict)


def live(at, contexts=1, textures=1, windows=None, visible=None, extra=None, **more):
	windows = contexts if windows is None else windows
	return s_state(at, inventory(contexts, textures, **(extra or {})), 3 * contexts, windows, windows if visible is None else visible,
		live=contexts, more=more)


def kept(at, textures=1, windows=1, visible=0, extra=None, **more):
	return s_state(at, inventory(1, textures, **(extra or {})), 3, windows, visible, retained=1, more=more)


def none(at, **more):
	return s_state(at, more=more)


@dataclass(frozen=True)
class s_site:
	"""The one call that has to fail, and where. Object numbers and fence values belong to the implementation."""
	call: str
	target: str
	role: str
	scope: str
	shown: str
	native: str
	queue: int = 1
	gate: str = 'closed'
	work: str = 'pending'


faults = {
	'signal': ('Signal', 'fence', 'E_FAIL', 'not_issued'),
	'register': ('SetEventOnCompletion', 'fence', 'E_FAIL', 'not_armed'),
	'memory': ('SetEventOnCompletion', 'fence', 'E_OUTOFMEMORY', 'not_armed'),
	'wait': ('WaitForSingleObject', 'event', 'WAIT_FAILED', 'not_waited'),
	'lost': ('WaitForSingleObject', 'event', 'WAIT_FAILED', 'not_waited'),
	'early': ('WaitForSingleObject', 'event', 'WAIT_OBJECT_0', 'not_waited'),
	'sentinel': ('GetCompletedValue', 'fence', 'UINT64_MAX', 'incomplete'),
	'unlisted': ('Signal', 'fence', 'DEVICE_REMOVED', 'not_issued'),
	'removed': ('Signal', 'fence', 'DEVICE_REMOVED', 'not_issued'),
	'device_read': ('GetCompletedValue', 'fence', 'DEVICE_HUNG', 'device_ok'),
	'device_wake': ('WaitForSingleObject', 'event', 'DEVICE_HUNG', 'device_ok'),
}


def site(fault, role, scope, **more):
	call, target, shown, native = faults[fault]
	return s_site(call, target, role, scope, shown, native, **more)


def setup(call, target, shown, native, gated=False):
	# queue 1 belongs to the healthy run that located the allocation
	return s_site(call, target, 'any', 'initialize', shown, native, 2 if gated else 0, 'closed' if gated else 'open', 'none')


@dataclass(frozen=True)
class s_case:
	step: int
	today: str # passed, red, unreached or guarded
	first: tuple = () # today's first forbidden action and the kind of object it hits; empty when a STATE line shows it
	sites: object = () # injected calls in order
	states: object = ()
	covers: str = ''
	may: tuple = () # further injected calls that a correct library may or may not reach. the states judge the difference

	def expected_sites(self, step):
		return self.sites(step) if callable(self.sites) else self.sites

	def expected_states(self, step):
		"""Destructors after main may not change anything, unless the case says so."""
		states = tuple(self.states(step) if callable(self.states) else self.states)
		if states and states[-1].at != 'exit':
			last = states[-1]
			states += (s_state('exit', last.kept, last.events, last.windows, last.visible, last.live, last.retained, last.more),)
		return states


cases = {}


def add(name, step, today, first=(), sites=(), states=(), covers='', may=()):
	if name in cases:
		raise ValueError(f'duplicate case {name}')
	cases[name] = s_case(step, today, first, sites, states, covers, may)


def failed_then_closed(textures=1, extra=None, **more):
	"""Step 2: the latch closed, so nothing more is issued and shutdown hands over the whole inventory."""
	return (s_state('failed', inventory(1, textures, **(extra or {})), 3, 1, 1, live=1, more=dict(after=quiet, faults=1, **more)),
		kept('end', textures, extra=extra, after=quiet, faults=1, **more))


def after_shutdown(labels=('shutdown', 'repeat'), textures=1, extra=None, **more):
	facts = dict(after=quiet, faults=1, **more)
	return (*(kept(at, textures, extra=extra, **facts) for at in labels),
		kept('fresh', textures, extra=extra, pixels=3, **{**facts, 'presents': more['presents'] + 3}))


add('healthy', 1, 'passed', states=(none('first', presents=5, pixels=5, quits=1, blocked=0, faults=0),
	none('second', presents=10, pixels=10, quits=1, blocked=0, faults=0)), covers='two full lifetimes, native order')
add('blocked', 1, 'passed', states=(none('end', blocked=5, faults=0),), covers='every healthy wait really waits')

refused = lambda **more: (none('refused', faults=entries + 1, **more), none('fresh', pixels=3))
add('window_creation', 1, 'passed', sites=(setup('CreateWindowEx', 'window', 'NULL', 'not_created'),) * (entries + 1),
	states=refused(created=0), covers='window creation throws')
add('window_binding', 1, 'passed', sites=(setup('SetWindowLongPtr', 'window', '0', 'not_set'),) * (entries + 1),
	states=refused(created=0), covers='user data refused at creation')
add('module_refused', 1, 'unreached', sites=(setup('GetModuleHandleEx', 'module', 'FALSE', 'not_referenced'),) * (entries + 1),
	states=refused(created=0), covers='module reference refused; today takes none, so this needs a candidate')
allocation = lambda name, gated: (setup('operator_new', name, 'bad_alloc', 'not_allocated', gated),) + (
	setup('operator_new', name, 'bad_alloc', 'not_allocated'),) * entries
add('backend_object', 1, 'passed', sites=allocation('backend', False), states=refused(blocked=0), covers='backend allocation throws')
add('renderer_object', 1, 'passed', sites=allocation('c_renderer', True), states=refused(blocked=1), covers='renderer allocation throws')
add('renderer_member', 1, 'passed', sites=allocation('c_resources', True), states=refused(blocked=1), covers='renderer constructor throws')
add('ninth_context', 1, 'red', ('public_result', 'ninth_context_opened'), states=(live('full', entries, 0, created=8),
	live('refused', entries, 0, created=8), live('freed', entries - 1, 0), live('fresh', entries - 1, 0, pixels=3), none('end')),
	covers='ninth context, no window flash')

add('close_idle', 1, 'passed', states=(live('closed', windows=(0, 1), visible=0, quits=1, presents=1), none('end', quits=1, presents=1)),
	covers='WM_CLOSE while idle')
for name in ('close_then_frame', 'close_open_frame'):
	add(name, 1, 'red', ('execute', 'after_close'), states=(live('closed', windows=(0, 1), visible=0, quits=1, presents=1),
		none('end', quits=1, presents=1)), covers='frames after WM_CLOSE' if name == 'close_then_frame' else 'WM_CLOSE inside an open frame')
nested = (live('closed', textures=0, presents=1), none('end', presents=1))
add('close_shutdown', 1, 'passed', states=nested, covers='shutdown from a message that WM_CLOSE sends')
add('close_restart', 1, 'passed', states=(live('closed', 2, 0, presents=2), none('end', presents=2)),
	covers='the same, and a new context gets the address of the old window object')
add('close_capture', 1, 'passed', states=nested, covers='shutdown while WM_CLOSE gives up the mouse capture')
add('close_window', 1, 'red', ('destroy_window', 'window'), states=(live('closed', visible=0, quits=1, presents=1, blocked=0),
	none('end', quits=1, blocked=1)), covers='WM_CLOSE with a frame in flight')

for fault in ('signal', 'register', 'wait', 'early', 'sentinel'):
	add(f'shutdown_{fault}', 1 if fault in ('signal', 'register') else 2, 'red', ('release', 'texture'),
		(site(fault, 'flush', 'shutdown'),), after_shutdown(presents=1), 'shutdown flush, repeated shutdown, a later context')
add('shutdown_global', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'render_reset'),), after_shutdown(presents=1),
	'render.reset() then window.reset()')
add('shutdown_interleaved', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'render_reset'),), (
	s_state('between', inventory(2, 2), 6, 2, None, live=1, retained=1, more=dict(after=quiet, pixels=1)),
	s_state('after', inventory(2, 2), 6, 2, 1, live=1, retained=1, more=dict(after=quiet, pixels=1)),
	kept('end', after=quiet, pixels=2)), 'a context starts between the two resets')
add('frame_custody', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'shutdown'),),
	after_shutdown(('shutdown',), extra=dict(upload=1), presents=3), 'grown heap in flight and a failed shutdown Signal')
add('shutdown_statistics', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'shutdown'),),
	after_shutdown(('shutdown',), extra=dict(query=2, readback=2), presents=3), 'the same with statistics on')
add('sibling_healthy', 1, 'passed', states=(live('sibling', pixels=4, blocked=0), none('end', pixels=4, blocked=0)),
	covers='a healthy context shuts down while the other is gated')
add('sibling_shutdown', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'shutdown'),), (
	kept('sibling', after=quiet, pixels=4, blocked=0), kept('fresh', after=quiet, pixels=7, blocked=0)),
	'the same next to retained work')
add('foreign_window', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'shutdown'),), (kept('shutdown', after=quiet),
	kept('destroyed', windows=0, after=quiet), kept('fresh', windows=0, after=quiet, pixels=3)), 'retained window destroyed by foreign code')
add('window_user_data', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'shutdown'),), (kept('shutdown', after=quiet), kept('late', after=quiet)),
	'SetWindowLongPtrW always fails after creation; late messages')
orphan = lambda at, **more: kept(at, windows=0, after=quiet, **more)
add('owner_ended', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'shutdown'),), (kept('retained', after=quiet),
	orphan('ended'), orphan('fresh', pixels=3)), 'owner thread ends; the entry still counts')
add('owner_reused', 1, 'red', ('release', 'texture'), (site('memory', 'flush', 'shutdown'),), (orphan('ended'), orphan('fresh', pixels=3)),
	'another thread with the same thread ID')
# only the window belongs to its thread, so a healthy context leaves nothing else behind
window_only = lambda at, contexts=1, visible=1, **more: s_state(at, windows=contexts, visible=visible, retained=contexts,
	more=dict(extra='none', **more))
add('thread_reset', 1, 'passed', states=(window_only('drained', presents=1, blocked=1), none('end', presents=9, blocked=1)),
	covers='worker draws and resets the renderer, the window goes on its own thread; nine times')
add('thread_destroy', 1, 'red', ('window_call', 'window'), states=(window_only('drained', blocked=1), none('fresh', blocked=1, pixels=3)),
	covers='healthy, destroyed on another thread: drains and releases there, the window stays as it is')
add('thread_destroy_eight', 1, 'red', ('window_call', 'window'), states=(window_only('drained', entries, entries, created=8),
	window_only('refused', entries, entries, created=8), live('collected', textures=0), none('end')),
	covers='eight of those: a third thread is refused, the owner collects them')
add('thread_reset_latched', 2, 'red', ('signal', 'fence'), (site('signal', 'frame', 'end_frame'),), (kept('reset', visible=(0, 1), after=quiet),
	kept('end', after=quiet)), 'renderer reset on a worker after an earlier failure: returns with the gate still closed')
add('thread_destroy_failed', 1, 'red', ('release', 'texture'), (site('signal', 'flush', 'shutdown'),), (
	kept('transferred', visible=1, after=quiet), kept('late', after=quiet), kept('fresh', after=quiet, pixels=3)),
	'the same with a failed Signal: transfers')
add('thread_destroy_latched', 2, 'red', ('signal', 'fence'), (site('signal', 'frame', 'end_frame'),), (
	kept('transferred', visible=1, after=quiet), kept('late', after=quiet), kept('fresh', after=quiet, pixels=3)),
	'the same after an earlier failure: no Signal, wait or window call')
add('thread_destroy_quit', 1, 'red', ('window_call', 'window'), states=(
	s_state('drained', inventory(1), 3, 2, 2, live=1, retained=1, more=dict(quits=0, blocked=1)),
	s_state('closed', inventory(1), 3, (1, 2), 1, live=1, retained=1, more=dict(quits=1, blocked=1)),
	window_only('end', quits=1, blocked=1)), covers='the same, then the last legacy window closes')
# nobody may ask about a window whose thread is gone, so its entry may stay
gone = lambda at, **more: s_state(at, more=dict(extra='none', classes=None, modules=(0, 1), **more))
add('thread_ended', 1, 'red', ('window_call', 'window'), states=(gone('drained'), gone('fresh', pixels=3)),
	covers='healthy, destroyed after its thread ended')
for name in ('destroy_vetoed', 'destroy_failed'):
	add(name, 1, 'red', (), () if name == 'destroy_vetoed' else (s_site('DestroyWindow', 'window', 'any', 'shutdown', 'FALSE',
		'not_destroyed', 0, 'open', 'none'),), (s_state('refused', windows=1, retained=1),
		s_state('late', windows=1, retained=1), none('fresh', pixels=3)),
		'DestroyWindow vetoed by a CBT hook' if name == 'destroy_vetoed' else 'DestroyWindow fails')
add('memory_collected', 1, 'red', ('release', 'texture'), (site('memory', 'flush', 'shutdown'),), (kept('shutdown', after=quiet),
	live('collected', 3, 0), none('fresh', pixels=3)), 'E_OUTOFMEMORY registration, collection and re-entry')
add('mixed_windows', 1, 'passed', states=(live('closed', windows=(0, 1), visible=0, quits=1, presents=1, pixels=1),
	none('end', quits=1)), covers='legacy DX11 window next to an enrolled one')
for name in ('exit_legacy', 'exit_context'):
	add(name, 1, 'passed', states=(live('end', presents=1, blocked=0), none('exit', presents=1, blocked=1)),
		covers='EXE exit without shutdown')

pinned_copy = dict(upload=1)
for fault in ('signal', 'register', 'memory', 'wait', 'early'):
	def opened(step, fault=fault):
		failed = live('failed', extra=pinned_copy, faults=1, presents=0)
		# E_OUTOFMEMORY is the only refusal that leaves the event idle. after any other, or a wake that cannot be trusted, it is
		# unknown and everything stays in both steps. step 1 has no latch yet and may still send its one flush Signal
		facts = dict(after=quiet if step == 2 else (quiet, quiet.replace('signals:0', 'signals:1')), faults=1)
		end = none('end', faults=1) if step == 1 and fault in ('signal', 'memory') else kept('end', extra=pinned_copy, **facts)
		# only a refused registration leaves a proven Signal behind it, so the next setup collects
		clean = fault == 'memory' or (step == 1 and fault == 'signal')
		return failed, end, none('fresh', faults=1, pixels=3) if clean else kept('fresh', extra=pinned_copy, pixels=3, **facts)
	# step 1 leaves today's ignored wait results as they are
	add(f'upload_{fault}_opened', 2 if fault in ('wait', 'early') else 1, 'red', ('srv_publish', 'texture') if fault in ('wait', 'early') else
		('release', 'upload'), (site(fault, 'upload', 'load'),), opened,
		'copy completes before shutdown: normal disposal in step 1, handed over in step 2, everything kept if the event is unknown')

for name, fault in {'event_unknown': 'register', 'event_unknown_wait': 'wait', 'event_unknown_early': 'early'}.items():
	add(name, 1, 'red', ('release', 'texture'), (site(fault, 'flush', 'shutdown'),), (kept('proven', after=quiet),
		kept('fresh', after=quiet, pixels=3)), 'proven fence but an unknown event: nothing may be collected')
add('removed_signal', 1, 'passed', states=(none('end'), none('fresh', pixels=3)), may=(s_site('Signal', 'fence', 'flush', 'shutdown',
	'DEVICE_REMOVED', 'not_issued', gate='open', work='none'),), covers='device removed and its last Signal fails: released at shutdown')

startups = {'vertices': dict(buffer=-1, upload=1, texture=-2), 'indices': dict(upload=1, texture=-2), 'white': dict(upload=1, texture=-1),
	'transparent': dict(upload=1)}
for name, extra in startups.items():
	def unwound(step, extra=extra):
		facts = dict(faults=2) if step == 1 else dict(faults=1, after=quiet)
		return (kept('failed', 0, extra=extra, **facts, presents=0), kept('fresh', 0, extra=extra, pixels=3, **facts))
	add(f'unwind_{name}', 1, 'red', ('release', 'upload'), (site('signal', 'upload', 'initialize'),), unwound,
		'startup upload and the unwind flush both fail; step 2 sends no unwind Signal', (site('signal', 'flush', 'initialize'),))
	add(f'startup_{name}', 2, 'red', ('release', 'upload'), (site('signal', 'upload', 'initialize'),),
		lambda step, extra=extra: unwound(2, extra), 'startup upload fails, no drain while unwinding')

add('module_copies', 1, 'red', ('public_result', 'second_copy_refused'), states=(live('both', 2, 1), live('one', 1, 0),
	live('fresh', 1, 0, pixels=4), none('none')), covers='two linked copies with overlapping setup and disposal')
add('module_unload', 1, 'red', ('signal', 'fence'), states=(none('end'),), covers='FreeLibrary with a live context')
for name in ('module_exit_legacy', 'module_exit_context'):
	add(name, 1, 'red', ('exit_call', 'hk_signal'), states=(live('end', textures=0),),
		covers='DLL at process exit: no native call at all')

for fault in ('signal', 'register', 'wait', 'early', 'sentinel'):
	add(f'upload_{fault}', 2, 'red', ('release', 'upload') if fault in ('signal', 'register') else ('srv_publish', 'texture'),
		(site(fault, 'upload', 'load'),), failed_then_closed(extra=pinned_copy, presents=0), 'image upload')
	add(f'unload_{fault}', 2, 'red', ('release', 'texture'), (site(fault, 'flush', 'unload'),), failed_then_closed(presents=1),
		'image unload, then a load that would reuse the slot')
	for name in ('release', 'recreate'):
		add(f'{name}_{fault}', 2, 'red', ('release', 'backbuffer'), (site(fault, 'flush', f'{name}_swapchain_buffers'),),
			failed_then_closed(presents=1), f'public {name}, then recreate')
	add(f'resize_{fault}', 2, 'red', ('release', 'backbuffer'), (site(fault, 'flush', 'begin_frame'),), failed_then_closed(presents=1),
		'automatic resize')
	if fault != 'signal':
		add(f'slot_{fault}', 2, 'red', ('unknown_event_registered', 'event') if fault == 'register' else ('allocator_reset', 'allocator'), (site(fault, 'frame', 'begin_frame'),),
			failed_then_closed(presents=2), 'wait for a slot that is still in use')
add('unload_deferred', 2, 'red', ('release', 'texture'), (site('signal', 'flush', 'end_frame'),), failed_then_closed(2, presents=2),
	'two unloads deferred to the end of a frame')
add('unload_two', 2, 'red', ('release', 'texture'), (site('signal', 'flush', 'unload'),), failed_then_closed(2, presents=1),
	'a second unload after the failure')
add('frame_signal', 2, 'red', ('allocator_reset', 'allocator'), (site('signal', 'frame', 'end_frame'),), failed_then_closed(presents=2),
	'frame Signal fails, the same slot comes again')
add('frame_retired', 2, 'red', ('release', 'upload'), (site('signal', 'frame', 'end_frame'),),
	failed_then_closed(extra=dict(upload=1), presents=2), 'the same with a retired heap')
add('frame_statistics', 2, 'red', ('allocator_reset', 'allocator'), (site('signal', 'frame', 'end_frame'),),
	failed_then_closed(extra=dict(query=2, readback=2), presents=2), 'the same with statistics on')
for name, fault, first in (('upload_framed', 'signal', ('release', 'upload')), ('upload_framed_wait', 'wait', ('srv_publish', 'texture'))):
	add(name, 2, 'red', first, (site(fault, 'upload', 'load'),), failed_then_closed(2, extra=pinned_copy, presents=0),
		'an upload fails while a frame is open: that frame is discarded')
add('unload_memory', 2, 'red', ('release', 'texture'), (site('memory', 'flush', 'unload'),), failed_then_closed(presents=1),
	'E_OUTOFMEMORY registration in a flush')
add('slot_memory', 2, 'red', (), (site('memory', 'frame', 'begin_frame'),), failed_then_closed(presents=2),
	'E_OUTOFMEMORY registration for a slot stops the context like any other failure')
add('slot_never', 2, 'passed', states=(live('drawn', presents=2, blocked=0), none('end', blocked=0)), covers='a never-issued slot needs no wait')
add('growth_lost', 2, 'red', ('public_result', 'device_lost_reported'), (s_site('CreateCommittedResource', 'upload', 'any', 'end_frame',
	'DEVICE_REMOVED', 'not_created'),), failed_then_closed(presents=1), 'heap growth reports removal, the device does not')
closing = s_site('Close', 'list', 'frame', 'end_frame', 'E_FAIL', 'closed', 0, 'open', 'none')
add('close_failed', 2, 'passed', sites=(closing,), states=(live('failed', presents=1, faults=1), none('end', presents=1, faults=1)),
	covers='failed frame Close alone still drains and disposes')
add('close_upload', 2, 'red', ('release', 'upload'), (closing, site('signal', 'upload', 'load')), (
	s_state('failed', inventory(1, 2, upload=1), 3, 1, 1, live=1, more=dict(after=quiet, faults=2, presents=1)),
	kept('end', 2, extra=pinned_copy, after=quiet, faults=2, presents=1)), 'failed frame Close, then a failed upload Signal')
add('latched_wait', 2, 'red', ('signal', 'fence'), (site('signal', 'frame', 'end_frame'),), failed_then_closed(presents=0),
	'wait_for_gpu on a stopped context returns at once')
add('latched_initialize', 2, 'red', ('public_result', 'stopped_context_initialized'), (site('signal', 'frame', 'end_frame'),),
	failed_then_closed(presents=0, created=1), 'initialize on a stopped context returns false and changes nothing')
for name, first in dict(release=('signal', 'fence'), recreate=('signal', 'fence'), present=('swapchain_index', 'chain'), resize=('signal', 'fence'),
	images=('execute', 'queue'), fonts=('rasterize', 'font')).items():
	add(f'latched_{name}', 2, 'red', first, (site('signal', 'frame', 'end_frame'),), failed_then_closed(2 if name == 'fonts' else 1, presents=0),
		{'release': 'public release after an earlier failure keeps the buffers', 'recreate': 'public recreate after an earlier failure',
			'present': 'post_present on a stopped context', 'resize': 'the window is resized after an earlier failure',
			'images': 'load and unload after an earlier failure', 'fonts': 'fonts after an earlier failure: refused before rasterizing'}[name])


def reported(call, target, scope, native, gated=True):
	"""That call reports removal, the device does not."""
	return (s_site(call, target, 'any', scope, 'DEVICE_REMOVED', native, 1, *(('closed', 'pending') if gated else ('open', 'none'))),)


def handed_over(inventories, *later, **more):
	"""The latch closed, with whatever is allowed to be left of the object whose creation failed."""
	facts = dict(after=quiet, faults=1, **more)
	return (s_state('failed', inventories, 3, 1, 1, live=1, more=facts), s_state('end', inventories, 3, 1, 0, retained=1, more=facts), *later)


# shutdown never proves anything after a failure, the next setup does if the last committed point covers everything
collected = none('fresh', after=quiet, pixels=3)
add('present_removed', 2, 'red', ('public_result', 'device_lost_reported'), reported('Present', 'chain', 'end_frame', 'not_presented'),
	failed_then_closed(presents=0), 'Present reports removal, the device does not')
bufferless = (inventory(1, backbuffer=-2), inventory(1))
for name, call, native, first in (('resize', 'ResizeBuffers', 'not_resized', ('public_result', 'device_lost_reported')),
	('resize_target', 'GetBuffer', 'not_referenced', ()), ('resize_desc', 'GetDesc1', 'not_read', ())):
	add(f'{name}_removed', 2, 'red', first, reported(call, 'chain', 'begin_frame', native, False), handed_over(bufferless, collected, presents=1),
		f'{call} in an automatic resize reports removal, the device does not')
for name, call, target, left in (('query', 'CreateQueryHeap', 'query', (inventory(1),)),
	('readback', 'CreateCommittedResource', 'readback', (inventory(1), inventory(1, query=1)))):
	add(f'statistics_{name}_removed', 2, 'red', (), reported(call, target, 'begin_frame', 'not_created'), handed_over(left, presents=1),
		'the same for a timestamp pair, inside an open frame')
for name, target, left in (('texture', 'texture', (inventory(1),)), ('staging', 'upload', (inventory(1), inventory(1, 2)))):
	add(f'load_{name}_removed', 2, 'red', (), reported('CreateCommittedResource', target, 'load', 'not_created'), handed_over(left, presents=1),
		'the same for an image')
for name, call, target, native, left in (('buffer', 'CreateCommittedResource', 'buffer', 'not_created', (-1,)),
	('staging', 'CreateCommittedResource', 'upload', 'not_created', (-1, 0)), ('map', 'Map', 'upload', 'not_mapped', (-1, 0))):
	add(f'startup_{name}_removed', 2, 'red', (), reported(call, target, 'initialize', native, False), (
		s_state('failed', tuple(inventory(1, 0, buffer=count, texture=-2) for count in left), 3, 1, 0, retained=1, more=dict(after=quiet, faults=1, presents=0)),
		collected), 'the same for the second quad buffer at startup: no drain while unwinding')
for fault in ('device_read', 'device_wake'):
	add(f'proof_{fault}', 2, 'red', ('public_result', 'image_from_a_lost_device'), (site(fault, 'upload', 'load', gate='open', work='none'),), (
		live('failed', extra=pinned_copy, after=quiet, faults=1, presents=0), none('end', after=quiet, faults=1),
		none('fresh', after=quiet, faults=1, pixels=3)), 'fence passed, but the device then reports removal: no proof, released as lost')
for name, role, scope, presents in (('slot', 'frame', 'begin_frame', 2), ('flush', 'flush', 'unload', 1)):
	for fault in ('device_read', 'device_wake'):
		facts = dict(after=quiet, faults=1)
		add(f'proof_{name}_{fault[7:]}', 2, 'red', ('public_result', 'removal_not_reported'), (site(fault, role, scope, gate='open', work='none'),), (
			live('failed', presents=presents, **facts), none('end', presents=presents, **facts), none('fresh', pixels=3, **facts)),
			'the same for a slot that comes round again' if name == 'slot' else 'the same for a flush')
stopped = site('signal', 'frame', 'end_frame', gate='open', work='none')
add('latched_removed', 2, 'red', ('signal_reused', 'fence'), (stopped,), (none('end', after=quiet, presents=0), none('fresh', after=quiet, pixels=3)),
	'the device goes after the context stopped: the next frame notices, shutdown releases')
# removal right before shutdown may also be noticed by the next setup, which collects
add('latched_removed_late', 2, 'red', (), (stopped,), (s_state('end', ('none', inventory(1)), (0, 3), (0, 1), 0, retained=1,
	more=dict(after=quiet, presents=0)), none('fresh', after=quiet, pixels=3)), 'the same without another frame')
add('lost_wake', 2, 'red', ('unknown_event_closed', 'event'), (site('lost', 'flush', 'render_reset'),), (s_state('end', events=1, retained=1, more=dict(faults=1)),
	s_state('fresh', events=1, retained=1, more=dict(pixels=3))), 'device removed while a wake is missing: only its event stays')
add('removed', 2, 'passed', states=(none('end'), none('fresh', pixels=3)), covers='RemoveDevice, then a new context')
add('removed_unlisted', 2, 'red', (), (site('unlisted', 'frame', 'end_frame'),), failed_then_closed(presents=0), 'unlisted removal reason')
add('two_contexts', 2, 'red', (), (site('signal', 'frame', 'end_frame'),), (
	s_state('failed', inventory(2, 2), 6, 2, 1, live=1, retained=1, more=dict(after=quiet, pixels=4)), kept('end', after=quiet, pixels=5)),
	'the other context keeps drawing')
add('upload_exhausted', 2, 'unreached', (), (s_site('count_issue', 'queue', 'any', 'none', 'exhausted', 'not_counted'),), (
	*failed_then_closed(2, presents=1), kept('fresh', 2, after=quiet, faults=1, presents=4, pixels=3)),
	'a copy that could no longer be signaled is neither recorded nor executed; today counts no issues')
add('module_pin', 2, 'unreached', (), (site('signal', 'frame', 'none'),
	s_site('GetModuleHandleEx', 'pin', 'any', 'none', 'FALSE', 'not_referenced', 0, 'open', 'none')),
	(kept('end', 0, after=quiet, modules=1, pins=0),), 'pinning fails: the ordinary reference is never released; today never pins')
refused_pin = s_site('GetModuleHandleEx', 'pin', 'any', 'shutdown', 'FALSE', 'not_referenced', 0, 'open', 'none')
add('module_pin_collected', 2, 'red', ('release', 'texture'), (site('memory', 'flush', 'shutdown'), refused_pin), (
	kept('shutdown', 0, after=quiet, modules=1, pins=0), live('collected', textures=0, after=quiet, modules=2, pins=0),
	none('end', after=quiet, modules=1, pins=0)), 'the same with an entry that empties later: its reference still stays')

# the test makes the forbidden call itself. says nothing about the library
for name, first in {
	'guard_reset': ('allocator_reset', 'allocator'), 'guard_descriptor': ('srv_write', 'heap'), 'guard_publish': ('srv_publish', 'texture'),
	'guard_mapped': ('mapped_write', 'upload'), 'guard_unmap': ('unmap', 'upload'), 'guard_event': ('close_event', 'event'),
	'guard_resize': ('resize_buffers', 'chain'), 'guard_present': ('present', 'guard'), 'guard_window': ('destroy_window', 'window'),
	'guard_window_again': ('destroy_window_again', 'window'), 'guard_window_call': ('window_call', 'window'),
	'guard_quiet': ('signal', 'fence'), 'guard_release': ('release', 'texture'),
	'guard_missed_release': ('missed_release', 'texture'), 'guard_unknown_event': ('unknown_event_closed', 'event'),
	'guard_unknown_wait': ('unknown_event_waited', 'event'), 'guard_poll': ('fence_polled', 'fence'), 'guard_sleep': ('sleep', 'none'),
	'guard_swapchain': ('swapchain_index', 'chain'), 'guard_rasterize': ('rasterize', 'font'),
	'guard_reused_value': ('signal_reused', 'fence'), 'guard_uncommitted_wait': ('uncommitted_wait', 'fence'),
}.items():
	add(name, 1, 'guarded', first)


# needs the issue counter of the merged library, which no stand-in has
counted = ('upload_exhausted',)


def selected(step):
	"""Step 1 also runs the step 2 cases that pass today: it may not break them."""
	return [name for name, case in cases.items() if case.step <= step or case.today == 'passed']

"""What a safe implementation must show in each case, written from the design and not from a run.

Slice 1a of docs/dx12_completion_design.md has two steps. Steps 3, 4 and 5 are those of slice 1b: budget, recovery with
status, limits. A case belongs to the step whose matrix asks for it. Where the right result differs between them, the entry
depends on `step`. Where the design leaves a choice, the entry lists every accepted value. `today` is the expected disposition
of the pinned library, and from step 3 on that of the library as slice 1a left it: the pinned one never meets those cases.
"""

from dataclasses import dataclass, field


banner = 'DX12 standalone Microsoft Basic Render Driver D3D layer=1 DXGI layer=1'
shaders = '[Shader Loader] Bytecode loaded: VS=6536B PS=6592B'
kinds = ('device', 'queue', 'chain', 'allocator', 'list', 'fence', 'heap', 'root', 'pso', 'texture', 'buffer', 'upload', 'query',
	'readback', 'backbuffer')
quiet = 'signals:0,waits:0,registrations:0,executes:0,presents:0'
entries = 8
steps = (1, 2, 3, 4, 5)
# only these may end on a removed device
removing = ('lost_wake', 'removed', 'removed_signal', 'latched_removed', 'latched_removed_late', 'sibling_present', 'sibling_signal', 'sibling_drain',
	'recover_removed', 'recover_healthy_removed', 'rearm_passed_removed')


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
	'timeout': ('WaitForSingleObject', 'event', 'WAIT_TIMEOUT', 'not_waited'),
	'late': ('WaitForSingleObject', 'event', 'WAIT_TIMEOUT', 'withheld'),
	'signal_late': ('Signal', 'fence', 'E_FAIL', 'issued'),
	'signal_removed': ('Signal', 'fence', 'S_OK', 'issued'),
	'settle': ('WaitForSingleObject', 'event', 'WAIT_FAILED', 'not_waited'),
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


def failed_then_closed(textures=1, extra=None, faults=1, **more):
	"""Step 2: the latch closed, so nothing more is issued and shutdown hands over the whole inventory."""
	facts = dict(after=quiet, faults=faults) | more
	return (s_state('failed', inventory(1, textures, **(extra or {})), 3, 1, 1, live=1, more=facts), kept('end', textures, extra=extra, **facts))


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
		facts = dict(after=quiet if step >= 2 else (quiet, quiet.replace('signals:0', 'signals:1')), faults=1)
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
refused_pin = s_site('GetModuleHandleEx', 'pin', 'any', 'shutdown', 'FALSE', 'not_referenced', 0, 'open', 'none')
# from slice 1b on this failure can still recover, so it pins only when the work is handed over (4.2)
add('module_pin', 2, 'unreached', (), lambda step: (site('signal', 'frame', 'none'), refused_pin if step >= 3 else
	s_site('GetModuleHandleEx', 'pin', 'any', 'none', 'FALSE', 'not_referenced', 0, 'open', 'none')),
	(kept('end', 0, after=quiet, modules=1, pins=0),), 'pinning fails: the ordinary reference is never released; today never pins')
add('module_pin_collected', 2, 'red', ('release', 'texture'), (site('memory', 'flush', 'shutdown'), refused_pin), (
	kept('shutdown', 0, after=quiet, modules=1, pins=0), live('collected', textures=0, after=quiet, modules=2, pins=0),
	none('end', after=quiet, modules=1, pins=0)), 'the same with an entry that empties later: its reference still stays')

# slice 1b, step 3. a wait that ran out leaves its event registered, and the context stopped
endless = ('unbounded_wait', 'event')
add('sibling_present', 3, 'red', ('public_result', 'presented_on_a_removed_device'), states=(none('end', presents=1), none('fresh', pixels=3)),
	covers='the device goes while a frame is open: that frame may still execute, but not Present')
add('sibling_signal', 3, 'red', ('present', 'chain'), (site('signal_removed', 'frame', 'end_frame', gate='open', work='none'),), (
	none('end', presents=0, after=quiet), none('fresh', presents=3, pixels=3, after=quiet)), 'the device goes right after the Signal of a frame: no Present')
add('sibling_drain', 3, 'passed', states=(none('end', presents=2), none('fresh', pixels=3)),
	covers='two contexts lose their device, one has noticed: both release')
add('slot_timeout', 3, 'red', endless, (site('timeout', 'frame', 'begin_frame'),), (s_state('failed', inventory(), 3, 1, 1, live=1,
	more=dict(after=quiet, faults=1, presents=2, pins=0)), kept('end', after=quiet, faults=1, presents=2, pins=1)), 'slot wait runs out: pinned at the handover, not before')
add('flush_timeout_unload', 3, 'red', endless, (site('timeout', 'flush', 'unload'),), failed_then_closed(presents=1), 'the flush of an unload runs out')
add('flush_timeout_release', 3, 'red', endless, (site('timeout', 'flush', 'release_swapchain_buffers'),), failed_then_closed(presents=1), 'of a public release')
add('flush_timeout_recreate', 3, 'red', endless, (site('timeout', 'flush', 'recreate_swapchain_buffers'),), failed_then_closed(presents=1), 'of a public recreate')
add('flush_timeout_resize', 3, 'red', endless, (site('timeout', 'flush', 'begin_frame'),), failed_then_closed(presents=1), 'of an automatic resize')
add('flush_timeout_shutdown', 3, 'red', endless, (site('timeout', 'flush', 'shutdown'),), (kept('shutdown', after=quiet), kept('repeat', after=quiet),
	none('fresh', after=quiet, pixels=3)), 'of a healthy shutdown: handed over, and collected once the queue is done')
add('upload_timeout', 3, 'red', endless, (site('timeout', 'upload', 'load'),), failed_then_closed(extra=pinned_copy, presents=0), 'upload wait runs out')
add('upload_framed_timeout', 3, 'red', endless, (site('timeout', 'upload', 'load'),), failed_then_closed(2, extra=pinned_copy, presents=0),
	'the same while a frame is open: that frame is discarded')
for name, extra in startups.items():
	add(f'startup_timeout_{name}', 3, 'red', endless, (site('timeout', 'upload', 'initialize'),), lambda step, extra=extra: (
		kept('failed', 0, extra=extra, faults=1, after=quiet, presents=0), kept('fresh', 0, extra=extra, faults=1, after=quiet, pixels=3)),
		'startup upload runs out: no Signal, wait or drain while unwinding')
add('unload_twenty', 3, 'red', endless, (site('timeout', 'flush', 'begin_frame'),), failed_then_closed(20, presents=1),
	'forgotten frame with 20 unloads and a pending resize: one wait in the whole call')
add('budget_shared', 3, 'red', ('public_result', 'unbounded_wait'), states=(none('end', faults=0),), covers='two waits of one call share its budget, the next call starts anew')
add('budget_spent', 3, 'red', endless, (site('late', 'flush', 'begin_frame'),), failed_then_closed(2, presents=1, after=quiet.replace('signals:0', 'signals:1')),
	'a wait that ran out leaves nothing for the next one in that call, also if its fence had passed')
add('budget_held', 3, 'red', ('public_result', 'unbounded_wait'), states=(none('end', faults=0),),
	covers='a delivered wait that took longer than it could last was held, by a debugger for example, and costs nothing')
add('startup_shared', 3, 'red', ('public_result', 'unbounded_wait'), (setup('operator_new', 'c_renderer', 'bad_alloc', 'not_allocated', True),),
	(none('refused'), none('fresh', pixels=3)), 'a slow startup upload, then the renderer allocation throws: the drain gets what is left')
add('budget_reused', 3, 'red', ('public_result', 'unbounded_wait'), (setup('operator_new', 'c_renderer', 'bad_alloc', 'not_allocated'),), (none('end'),),
	'another thread takes the entry before the scope of the failed setup ends')
withheld = lambda scope, **more: s_site('WaitForSingleObject', 'event', 'frame', scope, 'WAIT_TIMEOUT', 'withheld', **more)
add('rearm_late', 3, 'red', endless, (site('late', 'frame', 'begin_frame'),), (none('end', presents=10, pixels=3),),
	'slot needed again while its old wake is owed: awaited first, within one budget')
add('rearm_withheld', 3, 'red', endless, (site('late', 'frame', 'begin_frame'), withheld('begin_frame')), failed_then_closed(presents=6, faults=2),
	'that wake never comes: nothing is registered, the old registration is kept')
add('rearm_upload', 3, 'red', endless, (site('late', 'flush', 'unload'),), (none('end', pixels=1),), 'the same for the event of uploads and flushes')
add('rearm_passed', 5, 'red', endless, (site('late', 'frame', 'begin_frame'), withheld('begin_frame')), (none('end', faults=2),),
	'that wake never comes, but the new point passes meanwhile: the slot is used, nothing is registered. later the event works again')
add('rearm_passed_withheld', 5, 'red', endless, (site('late', 'frame', 'begin_frame'), *[withheld('begin_frame')] * 3, withheld('shutdown', gate='open', work='none')), (
	kept('end', after=quiet, faults=5), kept('early', after=quiet, faults=5), none('fresh', after=quiet, faults=5)),
	'the same three times, then shutdown: the owed event is never registered again, closed or lost')
add('rearm_passed_removed', 5, 'red', endless, (site('late', 'frame', 'begin_frame'), withheld('begin_frame')), (
	s_state('end', events=1, retained=1, more=dict(after=quiet, faults=2)), none('fresh', after=quiet, faults=2, pixels=3)),
	'the device goes while that wake is awaited: no proof, and its event stays until it has come')
add('rearm_passed_late', 5, 'red', endless, (site('late', 'frame', 'begin_frame'),), (none('end'),), 'that wake comes with the last of the budget and the new point has passed: nothing is left to wait for it, and nothing has to')
add('rearm_passed_upload', 5, 'red', endless, (site('late', 'flush', 'unload'), *[s_site('WaitForSingleObject', 'event', 'flush', 'load', 'WAIT_TIMEOUT', 'withheld')] * 2), (none('end', faults=3),), 'the same twice for uploads')
add('shutdown_late', 3, 'red', endless, (site('late', 'frame', 'begin_frame'),), (none('end', pins=0), none('fresh', pixels=3)),
	'healthy shutdown awaits an owed wake with what its flush left')
add('shutdown_withheld', 3, 'red', endless, (site('late', 'frame', 'begin_frame'), withheld('shutdown', gate='open', work='none')), (
	kept('end', after=quiet, faults=2), kept('early', after=quiet, faults=2, pixels=3), none('fresh', after=quiet, faults=2, pixels=6)),
	'that wake never comes: handed over after one wait, collected when it has')
add('sibling_timeout', 3, 'red', endless, (site('timeout', 'frame', 'begin_frame'),), (
	s_state('failed', inventory(2, 2), 6, 2, 1, live=1, retained=1, more=dict(after=quiet, pixels=4)), kept('end', after=quiet, pixels=5)),
	'the other context keeps drawing')
add('thread_reset_timeout', 3, 'red', endless, (site('timeout', 'frame', 'begin_frame'),), (kept('reset', visible=(0, 1), after=quiet), kept('end', after=quiet)),
	'renderer reset on a worker after a wait ran out: returns with the gate still closed')
add('legacy_restart', 3, 'red', endless, (site('timeout', 'frame', 'begin_frame', queue=1),), (
	s_state('full', inventory(entries, entries), 3 * entries, entries, 0, retained=entries),
	s_state('refused', inventory(entries, entries), 3 * entries, entries, 0, retained=entries, more=dict(created=entries))),
	'stop, shut down, start again: works until all entries are retained, then no window appears')
add('module_timeout', 3, 'red', endless, (site('timeout', 'frame', 'none'),), (kept('end', 0, after=quiet, modules=1, pins=1),),
	'DLL: stopped, shut down, freed by its host: stays loaded')

# slice 1b, step 4. the library as 1a left it has no such call. what a case checks in between is in cases.cpp
def signaled(count):
	return quiet.replace('signals:0', f'signals:{count}')


def recovers(name, sites, states=(none('end', pins=0),), covers=''):
	add(name, 4, 'unreached', (), sites, states, covers)


stopped_slot = site('timeout', 'frame', 'begin_frame')
idle = dict(gate='open', work='none')
attempt = lambda fault, **more: site(fault, 'flush', 'try_recover', **more)
recovers('recover_slot', (stopped_slot, stopped_slot), (live('recovered', pins=0), none('end', pins=0)), 'slot wait ran out: one Signal, back once it is proven, twice')
recovers('recover_polled', (stopped_slot,), covers='100 polls, one Signal')
for name, fault in (('recover_flush', 'timeout'), ('recover_flush_signal', 'signal'), ('recover_flush_memory', 'memory'), ('recover_flush_sentinel', 'sentinel')):
	recovers(name, (site(fault, 'flush', 'unload'),), covers='unload whose flush failed: a point that exists needs no Signal, the texture is credited once')
for name, fault in (('recover_upload', 'timeout'), ('recover_upload_signal', 'signal')):
	recovers(name, (site(fault, 'upload', 'load'),), covers='upload failed: never published, both buffers are returned')
recovers('recover_ring', (site('signal', 'frame', 'end_frame'),), covers='a slot whose Signal failed is used again without a wait, no value twice')
for name, sites in dict(frame=(site('signal_late', 'frame', 'end_frame'),), upload=(site('signal_late', 'upload', 'load'),),
	flush=(site('signal_late', 'flush', 'unload'),), attempt=(stopped_slot, attempt('signal_late'))).items():
	recovers(f'recover_burned_{name}', sites, covers='a Signal reported failure and arrives: only a fresh value proves')
	recovers(f'recover_burned_{name}_shown', (*sites, attempt('signal', **idle)), covers='the same while its fence already shows the burned value')
for name, count in (('recover_signals', 3), ('recover_signals_once', 1)):
	recovers(name, (stopped_slot,) + (attempt('signal'),) * count, failed_then_closed(presents=2, faults=1 + count, after=signaled(count), pins=(1, 2)),
		'every attempt fails: exhausted, kept, never signaled again')
recovers('recover_late_wake', (stopped_slot,), covers='proven, but one wake is still owed: not yet')
recovers('recover_unknown', (stopped_slot, site('settle', 'frame', 'try_recover', **idle)), (
	*failed_then_closed(2, presents=2, faults=2, after=signaled(1), pins=(1, 2)), kept('fresh', 2, faults=2, after=signaled(1), pixels=3)), 'the zero-time wait for that wake fails: stopped for good')
recovers('recover_refused', (site('wait', 'frame', 'begin_frame'),), (kept('end', after=quiet),), 'an unknown event does not recover, also when the queue is done')
recovers('recover_poisoned', (closing, site('signal', 'upload', 'load')), (none('end', faults=2),), 'failed frame Close, failed upload, recovery: uploads work, frames never again, normal drain')
recovers('recover_poisoned_again', (closing, site('signal', 'upload', 'load'), site('signal', 'upload', 'load')), (none('end', faults=3),), 'two stops on a failed frame list: each has its own attempts')
recovers('recover_removed', (stopped_slot,), (none('end', after=signaled(1)), none('fresh', pixels=3)), 'the device goes during a recovery')
recovers('recover_healthy_removed', (), (none('end'), none('fresh', pixels=3)), 'the device goes while nothing is wrong: try_recover asks it')
for name in ('before', 'stopped', 'after'):
	recovers(f'recover_closed_{name}', (site('timeout', 'flush', 'unload'),), (live('closed', visible=0, quits=1), none('end', quits=1, pins=0)),
		'WM_CLOSE before the stop, while stopped or after the recovery: stays closed, drains normally')
recovers('recover_closed_targets', (site('timeout', 'upload', 'load'),), (none('end', quits=0, pins=0),), 'closed after its targets were released: none come back')
add('handover_pinned', 4, 'passed', (), (site('signal', 'flush', 'shutdown'),), (kept('end', after=quiet, pins=(1, 2)),),
	'the module is pinned before the entry can be finished by the thread of its window')
recovers('recover_window_reset', (stopped_slot,), (kept('end', after=quiet),), 'window.reset() first: false, and the freed window is not touched')
recovers('recover_thread', (stopped_slot,), covers='wrong thread and open frame: false without a native call, reported once')
recovers('recover_same_size', (site('timeout', 'flush', 'unload'),), covers='targets are used again as they are')
recovers('recover_resized', (site('timeout', 'flush', 'unload'),), covers='resized while stopped: rebuilt once')
recovers('recover_resize_flush', (site('timeout', 'flush', 'begin_frame'),), covers='the flush of the resize itself ran out')
recovers('recover_no_targets', (site('timeout', 'upload', 'load'),), covers='targets were released before the stop')
recovers('recover_release_flush', (site('timeout', 'flush', 'none'),), covers='the flush of a public release ran out: the buffers are still there')
recovers('recover_upload_poison', (s_site('Close', 'list', 'upload', 'load', 'E_FAIL', 'closed', 0, 'open', 'none'), stopped_slot),
	covers='a failed upload list stays out of use, frames go on before and after')
recovers('recover_unlisted', (stopped_slot, s_site('Signal', 'fence', 'flush', 'try_recover', 'DEVICE_REMOVED', 'not_issued')), (kept('end', after=signaled(1), pins=(1, 2)),),
	'the device goes for an undocumented reason: stopped for good, kept')
recovers('recover_fonts', (stopped_slot,), covers='a font asked for while stopped is not rasterized and not remembered as failed')
recovers('recover_unload_reload', (site('timeout', 'flush', 'unload'), stopped_slot), covers='unloads while stopped: each slot credited once, replacements exact')
stamps = dict(query=2, readback=2)
recovers('recover_statistics', (site('signal', 'frame', 'end_frame'),), (live('recovered', extra=stamps), none('end')), 'no timestamps of the failed frame, those of later ones')
for name, call, target, scope, native in (('query', 'CreateQueryHeap', 'query', 'begin_frame', 'not_created'),
	('growth', 'CreateCommittedResource', 'upload', 'end_frame', 'not_created'), ('texture', 'CreateCommittedResource', 'texture', 'load', 'not_created'),
	('staging', 'CreateCommittedResource', 'upload', 'load', 'not_created'), ('present', 'Present', 'chain', 'end_frame', 'not_presented'),
	('resize', 'ResizeBuffers', 'chain', 'begin_frame', 'not_resized'), ('target', 'GetBuffer', 'chain', 'begin_frame', 'not_referenced')):
	recovers(f'recover_reported_{name}', reported(call, target, scope, native, False), (live('recovered', textures=2, extra=stamps if name == 'query' else None), none('end')),
		f'{call} reported removal, the device did not: works again, and what was missing is created')
recovers('recover_calls', (stopped_slot,), covers='release, recreate, post_present, wait and initialize while stopped change nothing')
recovers('recover_abandoned', (stopped_slot,), (kept('shutdown', after=signaled(1)), none('fresh', pixels=3)), 'shut down while recovering: collected by the point of the recovery')
recovers('module_recovered', (site('timeout', 'frame', 'none'),), (none('end', modules=0, pins=0),), 'DLL: stopped, recovered, shut down, freed: unloads')

# slice 1b, step 5. the test says how much is retained, so most of it shows without the new calls
def limited(name, today, rule, sites=(), states=(none('end', pins=0),), covers=''):
	add(name, 5, today, ('public_result', rule) if today == 'red' else (), sites, states, covers)


left = lambda queue: (site('memory', 'flush', 'shutdown', queue=queue),)
beside = lambda at, textures=2, extra=None, **more: s_state(at, inventory(2, textures, **(extra or {})), 6, 2, 1, live=1, retained=1, more=dict(after=quiet) | more)
over = lambda **more: (kept('end', after=quiet, **more),)
limited('limit_image', 'red', 'image_over_the_limit', covers='8192x8192 with the default limit: refused before anything is created, counted, logged once')
limited('limit_exact', 'red', 'image_over_the_limit', covers='exactly at the limit, and one byte over it')
limited('limit_retained_setup', 'red', 'setup_over_the_retained_limit', left(1), (kept('refused', after=quiet, created=1), kept('below', after=quiet, pixels=3),
	none('fresh', pixels=6)), 'too much is retained: no window; one byte less works; done work is collected first')
limited('limit_retained', 'red', 'image_over_the_limit', left(2) + (stopped_slot,), over(), 'image and font refused; frames, unload, recovery and shutdown go on')
limited('limit_overshoot', 'passed', '', (*left(2), site('signal', 'frame', 'end_frame')), (s_state('end', inventory(2, 2), 6, 2, 0, retained=2, more=dict(after=quiet)),),
	'a context that stops over the limit is kept all the same')
limited('limit_resize', 'red', 'resized_over_the_limit', left(2), over(), 'larger: skipped before the flush, once for each size; smaller: done')
limited('limit_resize_context', 'red', 'resized_over_the_limit', covers='the same with the limit of the context')
limited('limit_resize_released', 'red', 'resized_over_the_limit', left(2), over(), 'the same without targets: the buffers that exist are used')
stamps_of = lambda count: dict(query=count, readback=count)
limited('limit_growth', 'red', 'heap_grown_over_the_limit', left(2), (beside('limited', extra=stamps), *over()), 'the prefix is drawn and the rest counted, logged once')
limited('limit_statistics', 'red', 'timestamps_over_the_limit', left(2), (beside('limited'), *over()), 'samples are missing, the slots work later')
limited('limit_setup', 'red', 'setup_over_the_limit', states=(none('refused'), none('fresh', pixels=3)), covers='1 MiB, and nine limits that stop a setup at different parts')
limited('limit_setup_steps', 'red', 'setup_over_the_limit', covers='one byte less than each step of a setup needs: nothing over the limit is created, not even for a moment')
limited('limit_bytes', 'unreached', '', covers='the shown bytes equal those of the native objects through resizes, growth, timestamps and images')
limited('limit_bytes_refused', 'unreached', '', covers='refused enlargement, then rebuilt four times: same bytes as the native buffers, never over the limit')
limited('limit_bytes_resized', 'unreached', '', covers='the same with other window sizes between the refusal and the rebuilds, and without a frame in between')
limited('limit_bytes_minimized', 'unreached', '', covers='rebuilt twice while the window is minimized')
limited('limit_bytes_window_reset', 'unreached', '', covers='rebuilt four times after window.reset(): the size there was, and nothing read from the destroyed window')
for name, covers in dict(ended='begin_frame and end_frame with a resize still pending', abandoned='begin_frame and abandon_frame',
	forgotten='a frame was open and is forgotten', open='a frame was open and ends: not presented', targets='release, create and recreate').items():
	limited(f'window_reset_{name}', 'unreached', '', covers=f'window.reset() first, then {covers}. nothing is read from or written to the destroyed window')
limited('limit_font_raised', 'unreached', '', left(2), over(), 'the limit is raised while the refusal is being remembered: the font comes back')
limited('limit_font_size', 'unreached', '', left(2), over(), 'more room without enough of it: no attempt. exactly enough: loaded')
limited('limit_font_replaced', 'unreached', '', covers='a refused font beside an image replaced in every frame: rasterized once, there when it fits. without a refusal every freed texture counts')
limited('limit_font_slots', 'unreached', '', covers='one font waits for memory, another for a slot: neither is lost')
limited('limit_font_starved', 'unreached', '', covers='a refusal that never fits, then no real memory for a font: the next freed texture helps')
limited('retention_window_alive', 'unreached', '', states=(none('end', pins=0, pixels=3),), covers='only the window is left: no later setup on its thread collects it')
limited('limit_font_retained', 'red', 'font_over_the_limit', left(2), over(), 'rasterized once, again when less is retained')
limited('limit_font', 'red', 'font_over_the_limit', covers='the same with the limit of the context, a small image that fits and a huge one in every other frame')
limited('limit_font_heap', 'red', 'font_over_the_limit', covers='room without an unload: a replaced heap goes')
limited('limit_font_unasked', 'red', 'font_over_the_limit', covers='more room, then a huge image is refused with it before anybody asks for the font again')
limited('limit_extreme', 'unreached', '', left(2) + left(3), (s_state('end', inventory(2, 2), 6, 2, 0, retained=2, more=dict(after=quiet)),),
	'values near UINT64_MAX do not wrap, zero is refused, a lower limit counts at once')
limited('limit_entries', 'unreached', '', covers='ninth context: counted as such')
limited('retention_stats', 'unreached', '', (site('timeout', 'flush', 'unload', queue=2),), (
	s_state('retained', inventory(2, 3), 6, 2, 1, live=1, retained=1, more=dict(after=quiet)), none('end')),
	'equal to what was handed over, also for another thread while the owner takes it apart')
limited('retention_handover', 'unreached', '', (site('timeout', 'flush', 'unload'),), (kept('retained', 2, after=quiet), kept('fresh', 2, after=quiet, pixels=3)),
	'counted between the two halves of the handover too')
limited('retention_window', 'unreached', '', (), (window_only('drained'), none('end')), 'only its window is left, or nothing between two resets: counted, without bytes')
limited('retention_reader', 'unreached', '', (site('timeout', 'flush', 'unload'),), (none('end'),), covers='a thread that reads all the time')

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
for name, first, sites in (('guard_unbounded', endless, (site('timeout', 'frame', 'guard'),)), ('guard_rearm', ('event_rearmed', 'event'), ()),
	('guard_withheld', ('close_event', 'event'), ()), ('guard_owed_fence', ('release', 'fence'), ()),
	('guard_freed_window', ('public_result', 'window_used_after_free'), ())):
	add(name, 3, 'guarded', first, sites)


# needs the issue counter of the merged library, which no stand-in has
counted = ('upload_exhausted',)


def selected(step):
	"""Step 1 also runs the step 2 cases that pass today: it may not break them."""
	return [name for name, case in cases.items() if case.step <= step or (case.step == 2 and case.today == 'passed')]

import { InstanceBase, InstanceStatus, combineRgb } from '@companion-module/base'

// Mini Switcher module for Companion 5.x (module API 2.x).

// The switcher's number of mixes and inputs (2 and 8 unless it says otherwise; it can have up to 8 and 32).
// setCounts() changes them when the switcher reports others, and the actions, feedbacks, variables and presets
// are then made again.
let MIXES = [1, 2]
let INPUTS = [1, 2, 3, 4, 5, 6, 7, 8]
let mixChoices, inputChoices, sourceChoices
const range = (n) => Array.from({ length: n }, (_, k) => k + 1)
function setCounts(mixes, inputs) {
	MIXES = range(mixes)
	INPUTS = range(inputs)
	mixChoices = MIXES.map((id) => ({ id, label: `Mix ${id}` }))
	inputChoices = [{ id: 0, label: 'Black' }, ...INPUTS.map((id) => ({ id, label: `Input ${id}` }))]
	sourceChoices = inputChoices.filter((c) => c.id > 0)
}
setCounts(2, 8)
const EXTS = [1, 2, 3, 4] // external (sound card / Dante) audio inputs
const extChoices = EXTS.map((id) => ({ id, label: `Ext ${id}` }))
const onOff = [
	{ id: 'toggle', label: 'Toggle' },
	{ id: 'on', label: 'On' },
	{ id: 'off', label: 'Off' },
]
const routeChoices = [
	{ id: 'afv', label: 'Follow video' },
	{ id: 'on', label: 'Always on' },
	{ id: 'off', label: 'Off' },
]
const FPS = [23.976, 24, 25, 29.97, 30, 50, 59.94, 60]

const RED = combineRgb(229, 72, 77)
const GREEN = combineRgb(48, 164, 108)
const AMBER = combineRgb(201, 138, 0)
const BLUE = combineRgb(62, 99, 221)
const WHITE = combineRgb(255, 255, 255)
const BLACK = combineRgb(0, 0, 0)
const GREY = combineRgb(37, 44, 54)

const FEEDBACK_IDS = ['program', 'preview', 'transition_active', 'ftb', 'lt', 'dsk', 'mute', 'in_mute', 'route_is', 'input_connected', 'stream_live', 'rtmp_in_live', 'spout_in_live', 'usb_in_live', 'ext_mute', 'ext_route_is', 'recording', 'ndi_out']

// Option fields. Dropdowns that pick a keyword (toggle/on/off, route mode, ...) opt out of expression mode.
const mixOpt = () => ({ type: 'dropdown', id: 'mix', label: 'Mix', default: 1, choices: mixChoices })
const inputOpt = (choices = inputChoices) => ({ type: 'dropdown', id: 'input', label: 'Input', default: 1, choices })
const extOpt = () => ({ type: 'dropdown', id: 'ext', label: 'External audio input', default: 1, choices: extChoices })
const stateOpt = () => ({
	type: 'dropdown',
	id: 'state',
	label: 'State',
	default: 'toggle',
	choices: onOff,
	disableAutoExpression: true,
})
const routeOpt = () => ({
	type: 'dropdown',
	id: 'mode',
	label: 'Route',
	default: 'afv',
	choices: routeChoices,
	disableAutoExpression: true,
})

const num = (v) => Number(v)
const hms = (t) => {
	t = Math.max(0, Math.floor(t || 0))
	const h = Math.floor(t / 3600), m = Math.floor(t / 60) % 60, s = String(t % 60).padStart(2, "0")
	return h ? `${h}:${String(m).padStart(2, "0")}:${s}` : `${m}:${s}`
}
const onBody = (v) => (v === 'toggle' ? {} : { on: v === 'on' })
const toggleOrBool = (v) => (v === 'toggle' ? 'toggle' : v === 'on')

export default class SwitcherInstance extends InstanceBase {
	async init(config) {
		this.config = config
		this.state = null
		this.connected = null
		this.lastKey = ''
		this.updateStatus(InstanceStatus.Connecting)
		this.setActions()
		this.setFeedbacks()
		this.setVariables()
		this.setPresets()
		this.startPolling()
	}

	async destroy() {
		clearInterval(this.timer)
	}

	async configUpdated(config) {
		this.config = config
		this.lastKey = ''
		this.startPolling()
	}

	getConfigFields() {
		return [
			{ type: 'textinput', id: 'host', label: 'Switcher IP / host name', width: 8, default: '127.0.0.1' },
			{ type: 'number', id: 'port', label: 'Port', width: 4, min: 1, max: 65535, default: 8080 },
			{ type: 'number', id: 'poll', label: 'Poll interval (ms)', width: 4, min: 100, max: 5000, default: 250 },
		]
	}

	base() {
		return `http://${this.config.host || '127.0.0.1'}:${this.config.port || 8080}`
	}

	async call(path, body) {
		try {
			const r = await fetch(`${this.base()}/api/${path}`, {
				method: 'POST',
				headers: { 'Content-Type': 'application/json' },
				body: JSON.stringify(body ?? {}),
				signal: AbortSignal.timeout(5000),
			})
			if (r.ok) this.applyState(await r.json())
			else this.log('warn', `HTTP ${r.status} on ${path}`)
		} catch (e) {
			this.log('error', `${path}: ${e.message}`)
		}
	}

	startPolling() {
		clearInterval(this.timer)
		this.timer = setInterval(() => this.poll(), this.config.poll || 250)
		this.poll()
	}

	async poll() {
		try {
			const r = await fetch(`${this.base()}/api/state`, { signal: AbortSignal.timeout(2000) })
			this.applyState(await r.json())
			if (this.connected !== true) {
				this.connected = true
				this.updateStatus(InstanceStatus.Ok)
			}
		} catch (e) {
			if (this.connected !== false) {
				this.connected = false
				this.updateStatus(InstanceStatus.ConnectionFailure, e.message)
			}
		}
	}

	applyState(s) {
		if (!s || !s.mixes) return
		if (s.mixes.length !== MIXES.length || s.inputs.length !== INPUTS.length) {
			// another number of mixes or inputs: offer exactly those in the actions, feedbacks and presets
			setCounts(s.mixes.length, s.inputs.length)
			this.setActions()
			this.setFeedbacks()
			this.setVariables()
			this.setPresets()
			this.lastKey = ''
		}
		this.state = s
		const key = JSON.stringify(s)
		if (key === this.lastKey) return // nothing changed
		this.lastKey = key
		const name = (i) => (i === 0 ? 'Black' : (s.inputs[i - 1]?.label ?? `Input ${i}`))
		const v = {}
		for (const m of s.mixes) {
			v[`mix${m.id}_program`] = name(m.program)
			v[`mix${m.id}_preview`] = name(m.preview)
			v[`mix${m.id}_transition`] = m.transition.type
			v[`mix${m.id}_duration`] = m.transition.durationMs
			const st = m.stream
			v[`mix${m.id}_stream`] = st ? (st.state === 'live' ? 'LIVE' : st.state === 'starting' ? 'Connecting' : st.state === 'error' ? 'Error' : 'Off') : 'Off'
			v[`mix${m.id}_stream_kbps`] = st && st.state === 'live' ? Math.round(st.kbps) : 0
			const rc = m.record
			v[`mix${m.id}_record`] = rc && rc.active ? (rc.state === 'live' ? 'REC' : 'Starting') : rc && rc.error ? 'Error' : 'Off'
			v[`mix${m.id}_record_time`] = rc && rc.active ? hms(rc.seconds) : ''
			v[`mix${m.id}_ndi`] = m.ndi === false ? 'Off' : 'On'
		}
		for (const i of s.inputs) {
			v[`input${i.slot}_label`] = i.label
			const r = i.rtmp
			v[`input${i.slot}_rtmp`] = r && r.active ? (r.state === 'live' ? 'LIVE' : 'Waiting') : 'Off'
			const sp = i.spout
			v[`input${i.slot}_spout`] = sp && sp.active ? (sp.state === 'live' ? 'LIVE' : 'Waiting') : 'Off'
			const u = i.usb
			v[`input${i.slot}_usb`] = u && u.active ? (u.state === 'live' ? 'LIVE' : 'Waiting') : 'Off'
		}
		for (const x of s.ext ?? []) {
			v[`ext${x.id}_label`] = x.label
			v[`ext${x.id}_state`] = !x.device ? 'Off' : x.state === 'live' ? 'LIVE' : 'Waiting'
		}
		this.setVariableValues(v)
		this.checkFeedbacks(...FEEDBACK_IDS)
	}

	mix(id) {
		return this.state?.mixes?.find((m) => m.id === Number(id))
	}

	setActions() {
		this.setActionDefinitions({
			program: {
				name: 'Program (hard cut to input)',
				options: [mixOpt(), inputOpt()],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/program`, { input: num(a.options.input) }),
			},
			preview: {
				name: 'Preview input',
				options: [mixOpt(), inputOpt()],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/preview`, { input: num(a.options.input) }),
			},
			cut: {
				name: 'CUT (swap preview/program)',
				options: [mixOpt()],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/cut`),
			},
			auto: {
				name: 'AUTO transition',
				options: [mixOpt()],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/auto`),
			},
			transition: {
				name: 'Set transition type / duration',
				options: [
					mixOpt(),
					{
						type: 'dropdown',
						id: 'type',
						label: 'Type',
						default: 'mix',
						choices: [
							{ id: 'mix', label: 'Mix' },
							{ id: 'wipe', label: 'Wipe' },
						],
						disableAutoExpression: true,
					},
					{ type: 'number', id: 'dur', label: 'Duration (ms)', default: 1000, min: 100, max: 10000, asInteger: true, clampValues: true },
				],
				callback: async (a) =>
					this.call(`mix/${num(a.options.mix)}/transition`, { type: a.options.type, durationMs: num(a.options.dur) }),
			},
			stream_out: {
				name: 'Stream a mix out (RTMP / SRT)',
				options: [mixOpt(), stateOpt()],
				callback: async (a) =>
					this.call(`mix/${num(a.options.mix)}/stream`, {
						action: a.options.state === 'toggle' ? 'toggle' : a.options.state === 'on' ? 'start' : 'stop',
					}),
			},
			record: {
				name: 'Record a mix to a file',
				options: [mixOpt(), stateOpt()],
				callback: async (a) =>
					this.call(`mix/${num(a.options.mix)}/record`, {
						action: a.options.state === 'toggle' ? 'toggle' : a.options.state === 'on' ? 'start' : 'stop',
					}),
			},
			ndi_out: {
				name: 'NDI output of a mix on / off',
				options: [mixOpt(), stateOpt()],
				callback: async (a) => {
					const m = num(a.options.mix)
					const cur = this.mix(m)?.ndi !== false
					const on = a.options.state === 'toggle' ? !cur : a.options.state === 'on'
					await this.call('output', { mixes: MIXES.map((k) => (k === m ? { ndi: on } : {})) })
				},
			},
			stream_in: {
				name: 'RTMP / SRT input start / stop',
				options: [inputOpt(sourceChoices), stateOpt()],
				callback: async (a) => {
					const i = num(a.options.input)
					const on = a.options.state === 'toggle' ? !this.state?.inputs?.[i - 1]?.rtmp?.active : a.options.state === 'on'
					return this.call(`input/${i}/rtmp`, { action: on ? 'start' : 'stop' })
				},
			},
			usb_in: {
				name: 'USB camera input start / stop (uses the camera chosen on the Inputs tab)',
				options: [inputOpt(sourceChoices), stateOpt()],
				callback: async (a) => {
					const i = num(a.options.input)
					const on = a.options.state === 'toggle' ? !this.state?.inputs?.[i - 1]?.usb?.active : a.options.state === 'on'
					return this.call(`input/${i}/usb`, { action: on ? 'start' : 'stop' })
				},
			},
			usb_mirror: {
				name: 'USB camera mirror (flip left to right)',
				options: [inputOpt(sourceChoices), stateOpt()],
				callback: async (a) => {
					const i = num(a.options.input)
					const on = a.options.state === 'toggle' ? !this.state?.inputs?.[i - 1]?.usb?.mirror : a.options.state === 'on'
					return this.call(`input/${i}/usb`, { mirror: on })
				},
			},
			spout_in: {
				name: 'Spout input start / stop',
				options: [inputOpt(sourceChoices), stateOpt()],
				callback: async (a) => {
					const i = num(a.options.input)
					const on = a.options.state === 'toggle' ? !this.state?.inputs?.[i - 1]?.spout?.active : a.options.state === 'on'
					return this.call(`input/${i}/spout`, { action: on ? 'start' : 'stop' })
				},
			},
			ftb: {
				name: 'Fade to black',
				options: [mixOpt(), stateOpt()],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/ftb`, onBody(a.options.state)),
			},
			lt: {
				name: 'Lower third show / hide',
				options: [mixOpt(), stateOpt()],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/lt`, onBody(a.options.state)),
			},
			dsk: {
				name: 'Downstream key (NDI input with alpha)',
				options: [
					mixOpt(),
					{
						type: 'dropdown',
						id: 'input',
						label: 'Key source',
						default: -1,
						choices: [{ id: -1, label: '(keep current)' }, ...inputChoices],
					},
					stateOpt(),
				],
				callback: async (a) => {
					const body = { on: toggleOrBool(a.options.state) }
					if (num(a.options.input) >= 0) body.input = num(a.options.input)
					return this.call(`mix/${num(a.options.mix)}/dsk`, body)
				},
			},
			mute: {
				name: 'Mix audio mute',
				options: [mixOpt(), stateOpt()],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/audio`, { mute: toggleOrBool(a.options.state) }),
			},
			volume: {
				name: 'Mix audio volume',
				options: [mixOpt(), { type: 'number', id: 'pct', label: 'Volume (%)', default: 100, min: 0, max: 400, clampValues: true }],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/audio`, { volume: num(a.options.pct) / 100 }),
			},
			mix_delay: {
				name: 'Mix audio delay (ms)',
				options: [mixOpt(), { type: 'number', id: 'ms', label: 'Delay (ms)', default: 0, min: 0, max: 500, asInteger: true, clampValues: true }],
				callback: async (a) => this.call(`mix/${num(a.options.mix)}/audio`, { delayMs: num(a.options.ms) }),
			},
			in_mute: {
				name: 'Input audio mute',
				options: [inputOpt(sourceChoices), stateOpt()],
				callback: async (a) => this.call(`input/${num(a.options.input)}`, { mute: toggleOrBool(a.options.state) }),
			},
			in_scaling: {
				name: 'Input scaling (fit / fill / stretch / blurred background)',
				options: [
					inputOpt(sourceChoices),
					{
						type: 'dropdown',
						id: 'mode',
						label: 'Scaling',
						default: 'fit',
						choices: [
							{ id: 'fit', label: 'Fit (letterbox)' },
							{ id: 'fill', label: 'Fill (crop)' },
							{ id: 'stretch', label: 'Stretch' },
							{ id: 'blur', label: 'Fit + blurred background' },
						],
						disableAutoExpression: true,
					},
					{ type: 'number', id: 'blur', label: 'Background blur (0-100, blurred mode only)', default: 50, min: 0, max: 100, asInteger: true, clampValues: true },
				],
				callback: async (a) => this.call(`input/${num(a.options.input)}`, { fit: a.options.mode, blur: num(a.options.blur) }),
			},
			in_gain: {
				name: 'Input audio fader',
				options: [
					inputOpt(sourceChoices),
					{ type: 'number', id: 'db', label: 'Level (dB, -60 = off)', default: 0, min: -60, max: 10, clampValues: true },
				],
				callback: async (a) =>
					this.call(`input/${num(a.options.input)}`, { gain: num(a.options.db) <= -60 ? 0 : Math.pow(10, num(a.options.db) / 20) }),
			},
			ext_mute: {
				name: 'External audio mute',
				options: [extOpt(), stateOpt()],
				callback: async (a) => this.call(`ext/${num(a.options.ext)}`, { mute: toggleOrBool(a.options.state) }),
			},
			ext_gain: {
				name: 'External audio fader',
				options: [extOpt(), { type: 'number', id: 'db', label: 'Level (dB, -60 = off)', default: 0, min: -60, max: 10, clampValues: true }],
				callback: async (a) =>
					this.call(`ext/${num(a.options.ext)}`, { gain: num(a.options.db) <= -60 ? 0 : Math.pow(10, num(a.options.db) / 20) }),
			},
			ext_route: {
				name: 'External audio route to mix',
				options: [extOpt(), mixOpt(), routeOpt()],
				callback: async (a) => this.call(`ext/${num(a.options.ext)}`, { route: { [num(a.options.mix)]: a.options.mode } }),
			},
			route: {
				name: 'Input audio route to mix',
				options: [inputOpt(sourceChoices), mixOpt(), routeOpt()],
				callback: async (a) =>
					this.call(`input/${num(a.options.input)}`, { route: { [num(a.options.mix)]: a.options.mode } }),
			},
			output_format: {
				name: 'Output resolution / frame rate (restarts the affected mix)',
				options: [
					{ type: 'dropdown', id: 'mix', label: 'Mix', default: 0, choices: [{ id: 0, label: MIXES.length > 1 ? 'Every mix' : 'The mix' }, ...mixChoices], disableAutoExpression: true },
					{
						type: 'dropdown',
						id: 'res',
						label: 'Resolution',
						default: '1920x1080',
						choices: [
							{ id: '1280x720', label: '1280 x 720' },
							{ id: '1920x1080', label: '1920 x 1080' },
							{ id: '2560x1440', label: '2560 x 1440' },
							{ id: '3840x2160', label: '3840 x 2160' },
						],
						disableAutoExpression: true,
					},
					{
						type: 'dropdown',
						id: 'fps',
						label: 'Frame rate',
						default: 29.97,
						choices: FPS.map((f) => ({ id: f, label: `${f} fps` })),
						disableAutoExpression: true,
					},
				],
				callback: async (a) => {
					const [w, h] = String(a.options.res).split('x').map(Number)
					const fmt = { width: w, height: h, fps: num(a.options.fps) }
					const mix = num(a.options.mix)
					if (mix === 0) return this.call('output', fmt)
					return this.call('output', { mixes: MIXES.map((id) => (id === mix ? fmt : null)) })
				},
			},
			lt_source: {
				name: 'Lower third source (video input or built-in)',
				options: [
					{
						type: 'dropdown',
						id: 'input',
						label: 'Source',
						default: 0,
						choices: [{ id: 0, label: 'Built-in (text strap / PNG)' }, ...sourceChoices],
					},
				],
				callback: async (a) => this.call('lt', { input: num(a.options.input) }),
			},
			lt_graphic: {
				name: 'Set lower third graphic (PNG) / mode',
				options: [
					{ type: 'textinput', id: 'graphic', label: 'PNG file name (empty = built-in text strap)', default: '', useVariables: true },
					{
						type: 'dropdown',
						id: 'mode',
						label: 'PNG mode',
						default: 'strap',
						choices: [
							{ id: 'strap', label: 'Strap (slides in)' },
							{ id: 'fullscreen', label: 'Full screen (fades)' },
						],
						disableAutoExpression: true,
					},
				],
				// variables in the text field are expanded by Companion before the callback runs
				callback: async (a) => this.call('lt', { graphic: String(a.options.graphic), mode: a.options.mode }),
			},
			lt_text: {
				name: 'Set lower third text',
				options: [
					{ type: 'textinput', id: 'line1', label: 'Line 1', default: '', useVariables: true },
					{ type: 'textinput', id: 'line2', label: 'Line 2', default: '', useVariables: true },
				],
				callback: async (a) => this.call('lt', { line1: String(a.options.line1), line2: String(a.options.line2) }),
			},
		})
	}

	setFeedbacks() {
		this.setFeedbackDefinitions({
			program: {
				type: 'boolean',
				name: 'Input is on program',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [mixOpt(), inputOpt()],
				callback: (f) => this.mix(f.options.mix)?.program === num(f.options.input),
			},
			preview: {
				type: 'boolean',
				name: 'Input is on preview',
				defaultStyle: { bgcolor: GREEN, color: WHITE },
				options: [mixOpt(), inputOpt()],
				callback: (f) => this.mix(f.options.mix)?.preview === num(f.options.input),
			},
			stream_live: {
				type: 'boolean',
				name: 'Mix is streaming',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [mixOpt()],
				callback: (f) => ['starting', 'live'].includes(this.mix(f.options.mix)?.stream?.state),
			},
			recording: {
				type: 'boolean',
				name: 'Mix is recording',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [mixOpt()],
				callback: (f) => !!this.mix(f.options.mix)?.record?.active,
			},
			ndi_out: {
				type: 'boolean',
				name: 'Mix NDI output is on',
				defaultStyle: { bgcolor: GREEN, color: WHITE },
				options: [mixOpt()],
				callback: (f) => this.mix(f.options.mix)?.ndi !== false,
			},
			rtmp_in_live: {
				type: 'boolean',
				name: 'RTMP input is receiving',
				defaultStyle: { bgcolor: combineRgb(0, 80, 40), color: WHITE },
				options: [inputOpt(sourceChoices)],
				callback: (f) => this.state?.inputs?.[num(f.options.input) - 1]?.rtmp?.state === 'live',
			},
			usb_in_live: {
				type: 'boolean',
				name: 'USB camera input is receiving',
				defaultStyle: { bgcolor: combineRgb(0, 80, 40), color: WHITE },
				options: [inputOpt(sourceChoices)],
				callback: (f) => this.state?.inputs?.[num(f.options.input) - 1]?.usb?.state === 'live',
			},
			spout_in_live: {
				type: 'boolean',
				name: 'Spout input is receiving',
				defaultStyle: { bgcolor: combineRgb(0, 80, 40), color: WHITE },
				options: [inputOpt(sourceChoices)],
				callback: (f) => this.state?.inputs?.[num(f.options.input) - 1]?.spout?.state === 'live',
			},
			transition_active: {
				type: 'boolean',
				name: 'Transition running',
				defaultStyle: { bgcolor: BLUE, color: WHITE },
				options: [mixOpt()],
				callback: (f) => !!this.mix(f.options.mix)?.transition.active,
			},
			ftb: {
				type: 'boolean',
				name: 'Fade to black active',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [mixOpt()],
				callback: (f) => !!this.mix(f.options.mix)?.ftb,
			},
			lt: {
				type: 'boolean',
				name: 'Lower third shown',
				defaultStyle: { bgcolor: AMBER, color: WHITE },
				options: [mixOpt()],
				callback: (f) => !!this.mix(f.options.mix)?.lt,
			},
			dsk: {
				type: 'boolean',
				name: 'Downstream key on',
				defaultStyle: { bgcolor: AMBER, color: WHITE },
				options: [mixOpt()],
				callback: (f) => !!this.mix(f.options.mix)?.dsk?.on,
			},
			mute: {
				type: 'boolean',
				name: 'Mix audio muted',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [mixOpt()],
				callback: (f) => !!this.mix(f.options.mix)?.mute,
			},
			in_mute: {
				type: 'boolean',
				name: 'Input audio muted',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [inputOpt(sourceChoices)],
				callback: (f) => !!this.state?.inputs?.[num(f.options.input) - 1]?.mute,
			},
			ext_mute: {
				type: 'boolean',
				name: 'External audio muted',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [extOpt()],
				callback: (f) => !!this.state?.ext?.[num(f.options.ext) - 1]?.mute,
			},
			ext_route_is: {
				type: 'boolean',
				name: 'External audio route is',
				defaultStyle: { bgcolor: GREEN, color: WHITE },
				options: [extOpt(), mixOpt(), { ...routeOpt(), default: 'on' }],
				callback: (f) => this.state?.ext?.[num(f.options.ext) - 1]?.route?.[String(num(f.options.mix))] === f.options.mode,
			},
			route_is: {
				type: 'boolean',
				name: 'Input audio route is',
				defaultStyle: { bgcolor: GREEN, color: WHITE },
				options: [{ ...inputOpt(sourceChoices) }, mixOpt(), { ...routeOpt(), default: 'on' }],
				callback: (f) => this.state?.inputs?.[num(f.options.input) - 1]?.route?.[String(num(f.options.mix))] === f.options.mode,
			},
			input_connected: {
				type: 'boolean',
				name: 'Input has signal',
				defaultStyle: { bgcolor: combineRgb(0, 80, 40), color: WHITE },
				options: [inputOpt(sourceChoices)],
				callback: (f) => !!this.state?.inputs?.[num(f.options.input) - 1]?.connected,
			},
		})
	}

	setVariables() {
		const defs = {}
		for (const m of MIXES) {
			defs[`mix${m}_program`] = { name: `Mix ${m} program source` }
			defs[`mix${m}_preview`] = { name: `Mix ${m} preview source` }
			defs[`mix${m}_transition`] = { name: `Mix ${m} transition type` }
			defs[`mix${m}_duration`] = { name: `Mix ${m} transition duration (ms)` }
			defs[`mix${m}_stream`] = { name: `Mix ${m} stream state (LIVE / Connecting / Error / Off)` }
			defs[`mix${m}_stream_kbps`] = { name: `Mix ${m} stream bitrate (kbit/s)` }
			defs[`mix${m}_record`] = { name: `Mix ${m} recording state (REC / Starting / Error / Off)` }
			defs[`mix${m}_record_time`] = { name: `Mix ${m} recording time (m:ss, empty when not recording)` }
			defs[`mix${m}_ndi`] = { name: `Mix ${m} NDI output (On / Off)` }
		}
		for (const i of INPUTS) {
			defs[`input${i}_label`] = { name: `Input ${i} label` }
			defs[`input${i}_rtmp`] = { name: `Input ${i} RTMP state (LIVE / Waiting / Off)` }
			defs[`input${i}_spout`] = { name: `Input ${i} Spout state (LIVE / Waiting / Off)` }
			defs[`input${i}_usb`] = { name: `Input ${i} USB camera state (LIVE / Waiting / Off)` }
		}
		for (const e of EXTS) {
			defs[`ext${e}_label`] = { name: `External audio ${e} name` }
			defs[`ext${e}_state`] = { name: `External audio ${e} device state (LIVE / Waiting / Off)` }
		}
		this.setVariableDefinitions(defs)
	}

	setPresets() {
		const presets = {}
		const sections = []
		const btn = (name, text, actionId, options, feedbacks, bgcolor = GREY) => ({
			type: 'simple',
			name,
			style: { text, size: '14', color: WHITE, bgcolor },
			steps: [{ down: [{ actionId, options }], up: [] }],
			feedbacks,
		})
		const label = (i) => `$(${this.label}:input${i}_label)`

		for (const m of MIXES) {
			const pgm = []
			const pvw = []
			const ctl = []
			for (const i of INPUTS) {
				presets[`pgm_${m}_${i}`] = btn(`M${m} PGM ${i}`, label(i), 'program', { mix: m, input: i }, [
					{ feedbackId: 'program', options: { mix: m, input: i }, style: { bgcolor: RED, color: WHITE } },
				])
				presets[`pvw_${m}_${i}`] = btn(`M${m} PVW ${i}`, label(i), 'preview', { mix: m, input: i }, [
					{ feedbackId: 'preview', options: { mix: m, input: i }, style: { bgcolor: GREEN, color: WHITE } },
				])
				pgm.push(`pgm_${m}_${i}`)
				pvw.push(`pvw_${m}_${i}`)
			}
			presets[`cut_${m}`] = btn(`M${m} CUT`, `CUT\\nMIX ${m}`, 'cut', { mix: m }, [], RED)
			presets[`auto_${m}`] = btn(`M${m} AUTO`, `AUTO\\nMIX ${m}`, 'auto', { mix: m }, [
				{ feedbackId: 'transition_active', options: { mix: m }, style: { bgcolor: BLUE, color: WHITE } },
			])
			presets[`ftb_${m}`] = btn(`M${m} FTB`, `FTB\\nMIX ${m}`, 'ftb', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'ftb', options: { mix: m }, style: { bgcolor: RED, color: WHITE } },
			])
			presets[`lt_${m}`] = btn(`M${m} LT`, `LT\\nMIX ${m}`, 'lt', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'lt', options: { mix: m }, style: { bgcolor: AMBER, color: WHITE } },
			])
			presets[`dsk_${m}`] = btn(`M${m} DSK`, `DSK\\nMIX ${m}`, 'dsk', { mix: m, input: -1, state: 'toggle' }, [
				{ feedbackId: 'dsk', options: { mix: m }, style: { bgcolor: AMBER, color: WHITE } },
			])
			presets[`mute_${m}`] = btn(`M${m} MUTE`, `MUTE\\nMIX ${m}`, 'mute', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'mute', options: { mix: m }, style: { bgcolor: RED, color: WHITE } },
			])
			presets[`dur_${m}`] = {
				type: 'simple',
				name: `M${m} transition readout`,
				style: {
					text: `$(${this.label}:mix${m}_transition)\\n$(${this.label}:mix${m}_duration)ms`,
					size: '14',
					color: WHITE,
					bgcolor: BLACK,
				},
				steps: [{ down: [], up: [] }],
				feedbacks: [],
			}
			ctl.push(`cut_${m}`, `auto_${m}`, `ftb_${m}`, `lt_${m}`, `dsk_${m}`, `mute_${m}`, `dur_${m}`)
			sections.push({
				id: `mix${m}`,
				name: `Mix ${m}`,
				definitions: [
					{ id: `mix${m}-pgm`, type: 'simple', name: 'Program', presets: pgm },
					{ id: `mix${m}-pvw`, type: 'simple', name: 'Preview', presets: pvw },
					{ id: `mix${m}-ctl`, type: 'simple', name: 'Control', presets: ctl },
				],
			})
		}

		const inMute = []
		for (const i of INPUTS) {
			presets[`inmute_${i}`] = btn(`Input ${i} mute`, `MUTE\\n${label(i)}`, 'in_mute', { input: i, state: 'toggle' }, [
				{ feedbackId: 'in_mute', options: { input: i }, style: { bgcolor: RED, color: WHITE } },
			])
			inMute.push(`inmute_${i}`)
		}
		const extMute = []
		for (const e of EXTS) {
			presets[`extmute_${e}`] = btn(`Ext ${e} mute`, `MUTE\\n$(${this.label}:ext${e}_label)`, 'ext_mute', { ext: e, state: 'toggle' }, [
				{ feedbackId: 'ext_mute', options: { ext: e }, style: { bgcolor: RED, color: WHITE } },
			])
			extMute.push(`extmute_${e}`)
		}
		sections.push({
			id: 'input-audio',
			name: 'Input audio',
			definitions: [
				{ id: 'input-audio-mute', type: 'simple', name: 'Mute', presets: inMute },
				{ id: 'ext-audio-mute', type: 'simple', name: 'External audio (sound card) mute', presets: extMute },
			],
		})

		const strm = []
		for (const m of MIXES) {
			presets[`stream_${m}`] = btn(`Stream mix ${m}`, `STREAM\\nMIX ${m}\\n$(${this.label}:mix${m}_stream)`, 'stream_out', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'stream_live', options: { mix: m }, style: { bgcolor: RED, color: WHITE } },
			])
			strm.push(`stream_${m}`)
			presets[`rec_${m}`] = btn(`Record mix ${m}`, `REC\\nMIX ${m}\\n$(${this.label}:mix${m}_record_time)`, 'record', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'recording', options: { mix: m }, style: { bgcolor: RED, color: WHITE } },
			])
			strm.push(`rec_${m}`)
			presets[`ndi_${m}`] = btn(`NDI output mix ${m}`, `NDI OUT\\nMIX ${m}\\n$(${this.label}:mix${m}_ndi)`, 'ndi_out', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'ndi_out', options: { mix: m }, style: { bgcolor: GREEN, color: WHITE } },
			])
			strm.push(`ndi_${m}`)
		}
		for (const i of INPUTS) {
			presets[`rtmpin_${i}`] = btn(`RTMP input ${i}`, `RTMP IN\\n${label(i)}\\n$(${this.label}:input${i}_rtmp)`, 'stream_in', { input: i, state: 'toggle' }, [
				{ feedbackId: 'rtmp_in_live', options: { input: i }, style: { bgcolor: combineRgb(0, 80, 40), color: WHITE } },
			])
			strm.push(`rtmpin_${i}`)
			presets[`spoutin_${i}`] = btn(`Spout input ${i}`, `SPOUT\\n${label(i)}\\n$(${this.label}:input${i}_spout)`, 'spout_in', { input: i, state: 'toggle' }, [
				{ feedbackId: 'spout_in_live', options: { input: i }, style: { bgcolor: combineRgb(0, 80, 40), color: WHITE } },
			])
			strm.push(`spoutin_${i}`)
			presets[`usbin_${i}`] = btn(`USB camera input ${i}`, `USB CAM\\n${label(i)}\\n$(${this.label}:input${i}_usb)`, 'usb_in', { input: i, state: 'toggle' }, [
				{ feedbackId: 'usb_in_live', options: { input: i }, style: { bgcolor: combineRgb(0, 80, 40), color: WHITE } },
			])
			strm.push(`usbin_${i}`)
		}
		sections.push({
			id: 'streaming',
			name: 'Streaming',
			definitions: [{ id: 'streaming-ctl', type: 'simple', name: 'Recording, NDI out, RTMP / SRT out and in', presets: strm }],
		})

		this.setPresetDefinitions(sections, presets)
	}
}

export const UpgradeScripts = []

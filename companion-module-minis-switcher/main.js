import { InstanceBase, InstanceStatus, runEntrypoint, combineRgb } from '@companion-module/base'

const MIXES = [1, 2]
const INPUTS = [1, 2, 3, 4, 5, 6, 7, 8]
const mixChoices = MIXES.map((id) => ({ id, label: `Mix ${id}` }))
const inputChoices = [{ id: 0, label: 'Black' }, ...INPUTS.map((id) => ({ id, label: `Input ${id}` }))]
const onOff = [
	{ id: 'toggle', label: 'Toggle' },
	{ id: 'on', label: 'On' },
	{ id: 'off', label: 'Off' },
]

const RED = combineRgb(229, 72, 77)
const GREEN = combineRgb(48, 164, 108)
const AMBER = combineRgb(201, 138, 0)
const BLUE = combineRgb(62, 99, 221)
const WHITE = combineRgb(255, 255, 255)
const BLACK = combineRgb(0, 0, 0)
const GREY = combineRgb(37, 44, 54)

const onBody = (v) => (v === 'toggle' ? {} : { on: v === 'on' })

class SwitcherInstance extends InstanceBase {
	async init(config) {
		this.config = config
		this.state = null
		this.connected = false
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
		this.startPolling()
	}

	getConfigFields() {
		return [
			{ type: 'textinput', id: 'host', label: 'Switcher IP / host', width: 8, default: '127.0.0.1' },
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
				signal: AbortSignal.timeout(2000),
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
			if (!this.connected) {
				this.connected = true
				this.updateStatus(InstanceStatus.Ok)
			}
		} catch (e) {
			if (this.connected || this.connected === null) {
				this.connected = false
				this.updateStatus(InstanceStatus.ConnectionFailure, e.message)
			}
		}
	}

	applyState(s) {
		this.state = s
		const name = (i) => (i === 0 ? 'Black' : (s.inputs[i - 1]?.label ?? `Input ${i}`))
		const v = {}
		for (const m of s.mixes) {
			v[`mix${m.id}_program`] = name(m.program)
			v[`mix${m.id}_preview`] = name(m.preview)
			v[`mix${m.id}_transition`] = m.transition.type
			v[`mix${m.id}_duration`] = m.transition.durationMs
		}
		for (const i of s.inputs) v[`input${i.slot}_label`] = i.label
		this.setVariableValues(v)
		this.checkFeedbacks()
	}

	mix(id) {
		return this.state?.mixes?.find((m) => m.id === Number(id))
	}

	setActions() {
		const mixOpt = { type: 'dropdown', id: 'mix', label: 'Mix', default: 1, choices: mixChoices }
		const inOpt = { type: 'dropdown', id: 'input', label: 'Input', default: 1, choices: inputChoices }
		this.setActionDefinitions({
			program: {
				name: 'Program (hard cut to input)',
				options: [mixOpt, inOpt],
				callback: async (a) => this.call(`mix/${a.options.mix}/program`, { input: a.options.input }),
			},
			preview: {
				name: 'Preview input',
				options: [mixOpt, inOpt],
				callback: async (a) => this.call(`mix/${a.options.mix}/preview`, { input: a.options.input }),
			},
			cut: {
				name: 'CUT (swap preview/program)',
				options: [mixOpt],
				callback: async (a) => this.call(`mix/${a.options.mix}/cut`),
			},
			auto: {
				name: 'AUTO transition',
				options: [mixOpt],
				callback: async (a) => this.call(`mix/${a.options.mix}/auto`),
			},
			transition: {
				name: 'Set transition type / duration',
				options: [
					mixOpt,
					{
						type: 'dropdown',
						id: 'type',
						label: 'Type',
						default: 'mix',
						choices: [
							{ id: 'mix', label: 'Mix' },
							{ id: 'wipe', label: 'Wipe' },
						],
					},
					{ type: 'number', id: 'dur', label: 'Duration (ms)', default: 1000, min: 100, max: 10000 },
				],
				callback: async (a) =>
					this.call(`mix/${a.options.mix}/transition`, { type: a.options.type, durationMs: a.options.dur }),
			},
			ftb: {
				name: 'Fade to black',
				options: [mixOpt, { type: 'dropdown', id: 'state', label: 'State', default: 'toggle', choices: onOff }],
				callback: async (a) => this.call(`mix/${a.options.mix}/ftb`, onBody(a.options.state)),
			},
			lt: {
				name: 'Lower third on/off',
				options: [mixOpt, { type: 'dropdown', id: 'state', label: 'State', default: 'toggle', choices: onOff }],
				callback: async (a) => this.call(`mix/${a.options.mix}/lt`, onBody(a.options.state)),
			},
			dsk: {
				name: 'Downstream key (NDI input with alpha)',
				options: [
					mixOpt,
					{
						type: 'dropdown',
						id: 'input',
						label: 'Key source',
						default: -1,
						choices: [{ id: -1, label: '(keep current)' }, ...inputChoices],
					},
					{ type: 'dropdown', id: 'state', label: 'State', default: 'toggle', choices: onOff },
				],
				callback: async (a) => {
					const body = { on: a.options.state === 'toggle' ? 'toggle' : a.options.state === 'on' }
					if (Number(a.options.input) >= 0) body.input = Number(a.options.input)
					return this.call(`mix/${a.options.mix}/dsk`, body)
				},
			},
			mute: {
				name: 'Mix audio mute',
				options: [mixOpt, { type: 'dropdown', id: 'state', label: 'State', default: 'toggle', choices: onOff }],
				callback: async (a) =>
					this.call(`mix/${a.options.mix}/audio`, {
						mute: a.options.state === 'toggle' ? 'toggle' : a.options.state === 'on',
					}),
			},
			volume: {
				name: 'Mix audio volume',
				options: [mixOpt, { type: 'number', id: 'pct', label: 'Volume (%)', default: 100, min: 0, max: 200 }],
				callback: async (a) => this.call(`mix/${a.options.mix}/audio`, { volume: a.options.pct / 100 }),
			},
			in_mute: {
				name: 'Input audio mute',
				options: [
					{ type: 'dropdown', id: 'input', label: 'Input', default: 1, choices: inputChoices.filter((c) => c.id > 0) },
					{ type: 'dropdown', id: 'state', label: 'State', default: 'toggle', choices: onOff },
				],
				callback: async (a) =>
					this.call(`input/${a.options.input}`, {
						mute: a.options.state === 'toggle' ? 'toggle' : a.options.state === 'on',
					}),
			},
			in_gain: {
				name: 'Input audio fader',
				options: [
					{ type: 'dropdown', id: 'input', label: 'Input', default: 1, choices: inputChoices.filter((c) => c.id > 0) },
					{ type: 'number', id: 'db', label: 'Level (dB, -60 = off)', default: 0, min: -60, max: 10 },
				],
				callback: async (a) =>
					this.call(`input/${a.options.input}`, { gain: a.options.db <= -60 ? 0 : Math.pow(10, a.options.db / 20) }),
			},
			route: {
				name: 'Input audio route to mix',
				options: [
					{ type: 'dropdown', id: 'input', label: 'Input', default: 1, choices: inputChoices.filter((c) => c.id > 0) },
					mixOpt,
					{
						type: 'dropdown',
						id: 'mode',
						label: 'Route',
						default: 'afv',
						choices: [
							{ id: 'afv', label: 'Follow video' },
							{ id: 'on', label: 'Always on' },
							{ id: 'off', label: 'Off' },
						],
					},
				],
				callback: async (a) =>
					this.call(`input/${a.options.input}`, { route: { [a.options.mix]: a.options.mode } }),
			},
			mix_delay: {
				name: 'Mix audio delay (ms)',
				options: [mixOpt, { type: 'number', id: 'ms', label: 'Delay (ms)', default: 0, min: 0, max: 500 }],
				callback: async (a) => this.call(`mix/${a.options.mix}/audio`, { delayMs: a.options.ms }),
			},
			lt_source: {
				name: 'Lower third source (video input or built-in)',
				options: [
					{
						type: 'dropdown',
						id: 'input',
						label: 'Source',
						default: 0,
						choices: [{ id: 0, label: 'Built-in (text strap / PNG)' }, ...INPUTS.map((id) => ({ id, label: `Input ${id}` }))],
					},
				],
				callback: async (a) => this.call('lt', { input: Number(a.options.input) }),
			},
			lt_graphic: {
				name: 'Set lower third graphic (PNG) / mode',
				options: [
					{
						type: 'textinput',
						id: 'graphic',
						label: 'PNG file name (empty = built-in text strap)',
						default: '',
						useVariables: true,
					},
					{
						type: 'dropdown',
						id: 'mode',
						label: 'PNG mode',
						default: 'strap',
						choices: [
							{ id: 'strap', label: 'Strap (slides in)' },
							{ id: 'fullscreen', label: 'Full screen (fades)' },
						],
					},
				],
				callback: async (a, ctx) =>
					this.call('lt', { graphic: await ctx.parseVariablesInString(a.options.graphic), mode: a.options.mode }),
			},
			lt_text: {
				name: 'Set lower third text',
				options: [
					{ type: 'textinput', id: 'line1', label: 'Line 1', default: '', useVariables: true },
					{ type: 'textinput', id: 'line2', label: 'Line 2', default: '', useVariables: true },
				],
				callback: async (a, ctx) =>
					this.call('lt', {
						line1: await ctx.parseVariablesInString(a.options.line1),
						line2: await ctx.parseVariablesInString(a.options.line2),
					}),
			},
		})
	}

	setFeedbacks() {
		const mixOpt = { type: 'dropdown', id: 'mix', label: 'Mix', default: 1, choices: mixChoices }
		const inOpt = { type: 'dropdown', id: 'input', label: 'Input', default: 1, choices: inputChoices }
		this.setFeedbackDefinitions({
			program: {
				type: 'boolean',
				name: 'Input is on program',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [mixOpt, inOpt],
				callback: (f) => this.mix(f.options.mix)?.program === Number(f.options.input),
			},
			preview: {
				type: 'boolean',
				name: 'Input is on preview',
				defaultStyle: { bgcolor: GREEN, color: WHITE },
				options: [mixOpt, inOpt],
				callback: (f) => this.mix(f.options.mix)?.preview === Number(f.options.input),
			},
			transition_active: {
				type: 'boolean',
				name: 'Transition running',
				defaultStyle: { bgcolor: BLUE, color: WHITE },
				options: [mixOpt],
				callback: (f) => !!this.mix(f.options.mix)?.transition.active,
			},
			ftb: {
				type: 'boolean',
				name: 'Fade to black active',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [mixOpt],
				callback: (f) => !!this.mix(f.options.mix)?.ftb,
			},
			lt: {
				type: 'boolean',
				name: 'Lower third on',
				defaultStyle: { bgcolor: AMBER, color: WHITE },
				options: [mixOpt],
				callback: (f) => !!this.mix(f.options.mix)?.lt,
			},
			mute: {
				type: 'boolean',
				name: 'Mix audio muted',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [mixOpt],
				callback: (f) => !!this.mix(f.options.mix)?.mute,
			},
			dsk: {
				type: 'boolean',
				name: 'Downstream key on',
				defaultStyle: { bgcolor: AMBER, color: WHITE },
				options: [mixOpt],
				callback: (f) => !!this.mix(f.options.mix)?.dsk?.on,
			},
			in_mute: {
				type: 'boolean',
				name: 'Input audio muted',
				defaultStyle: { bgcolor: RED, color: WHITE },
				options: [
					{ type: 'dropdown', id: 'input', label: 'Input', default: 1, choices: inputChoices.filter((c) => c.id > 0) },
				],
				callback: (f) => !!this.state?.inputs?.[Number(f.options.input) - 1]?.mute,
			},
			route_is: {
				type: 'boolean',
				name: 'Input audio route is',
				defaultStyle: { bgcolor: GREEN, color: WHITE },
				options: [
					{ type: 'dropdown', id: 'input', label: 'Input', default: 1, choices: inputChoices.filter((c) => c.id > 0) },
					mixOpt,
					{
						type: 'dropdown',
						id: 'mode',
						label: 'Route',
						default: 'on',
						choices: [
							{ id: 'afv', label: 'Follow video' },
							{ id: 'on', label: 'Always on' },
							{ id: 'off', label: 'Off' },
						],
					},
				],
				callback: (f) =>
					this.state?.inputs?.[Number(f.options.input) - 1]?.route?.[String(f.options.mix)] === f.options.mode,
			},
			input_connected: {
				type: 'boolean',
				name: 'Input has signal',
				defaultStyle: { bgcolor: combineRgb(0, 80, 40), color: WHITE },
				options: [inOpt],
				callback: (f) => !!this.state?.inputs?.[Number(f.options.input) - 1]?.connected,
			},
		})
	}

	setVariables() {
		const defs = []
		for (const m of MIXES) {
			defs.push({ variableId: `mix${m}_program`, name: `Mix ${m} program source` })
			defs.push({ variableId: `mix${m}_preview`, name: `Mix ${m} preview source` })
			defs.push({ variableId: `mix${m}_transition`, name: `Mix ${m} transition type` })
			defs.push({ variableId: `mix${m}_duration`, name: `Mix ${m} transition duration (ms)` })
		}
		for (const i of INPUTS) defs.push({ variableId: `input${i}_label`, name: `Input ${i} label` })
		this.setVariableDefinitions(defs)
	}

	setPresets() {
		const p = {}
		const btn = (category, name, text, actionId, options, feedbacks, bg = GREY) => ({
			type: 'button',
			category,
			name,
			style: { text, size: '14', color: WHITE, bgcolor: bg },
			steps: [{ down: [{ actionId, options }], up: [] }],
			feedbacks,
		})
		for (const m of MIXES) {
			for (const i of INPUTS) {
				const label = `$(${this.label}:input${i}_label)`
				p[`pgm_${m}_${i}`] = btn(`Mix ${m} Program`, `M${m} PGM ${i}`, label, 'program', { mix: m, input: i }, [
					{ feedbackId: 'program', options: { mix: m, input: i }, style: { bgcolor: RED, color: WHITE } },
				])
				p[`pvw_${m}_${i}`] = btn(`Mix ${m} Preview`, `M${m} PVW ${i}`, label, 'preview', { mix: m, input: i }, [
					{ feedbackId: 'preview', options: { mix: m, input: i }, style: { bgcolor: GREEN, color: WHITE } },
				])
			}
			p[`cut_${m}`] = btn(`Mix ${m} Control`, `M${m} CUT`, `CUT\\nMIX ${m}`, 'cut', { mix: m }, [], RED)
			p[`auto_${m}`] = btn(`Mix ${m} Control`, `M${m} AUTO`, `AUTO\\nMIX ${m}`, 'auto', { mix: m }, [
				{ feedbackId: 'transition_active', options: { mix: m }, style: { bgcolor: BLUE, color: WHITE } },
			])
			p[`ftb_${m}`] = btn(`Mix ${m} Control`, `M${m} FTB`, `FTB\\nMIX ${m}`, 'ftb', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'ftb', options: { mix: m }, style: { bgcolor: RED, color: WHITE } },
			])
			p[`lt_${m}`] = btn(`Mix ${m} Control`, `M${m} LT`, `LT\\nMIX ${m}`, 'lt', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'lt', options: { mix: m }, style: { bgcolor: AMBER, color: WHITE } },
			])
			p[`dsk_${m}`] = btn(`Mix ${m} Control`, `M${m} DSK`, `DSK\\nMIX ${m}`, 'dsk', { mix: m, input: -1, state: 'toggle' }, [
				{ feedbackId: 'dsk', options: { mix: m }, style: { bgcolor: AMBER, color: WHITE } },
			])
			p[`mute_${m}`] = btn(`Mix ${m} Control`, `M${m} MUTE`, `MUTE\\nMIX ${m}`, 'mute', { mix: m, state: 'toggle' }, [
				{ feedbackId: 'mute', options: { mix: m }, style: { bgcolor: RED, color: WHITE } },
			])
			if (m === 1)
				for (const i of INPUTS)
					p[`inmute_${i}`] = btn('Input audio', `Input ${i} mute`, `MUTE\\n$(${this.label}:input${i}_label)`, 'in_mute', { input: i, state: 'toggle' }, [
						{ feedbackId: 'in_mute', options: { input: i }, style: { bgcolor: RED, color: WHITE } },
					])
			p[`dur_${m}`] = {
				type: 'button',
				category: `Mix ${m} Control`,
				name: `M${m} transition readout`,
				style: {
					text: `$(${this.label}:mix${m}_transition)\\n$(${this.label}:mix${m}_duration)ms`,
					size: '14',
					color: WHITE,
					bgcolor: BLACK,
				},
				steps: [],
				feedbacks: [],
			}
		}
		this.setPresetDefinitions(p)
	}
}

runEntrypoint(SwitcherInstance, [])

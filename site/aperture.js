'use strict'

const one = (selector, parent = document) => parent.querySelector(selector)
const all = (selector, parent = document) => [...parent.querySelectorAll(selector)]
const russian = () => document.documentElement.lang === 'ru'
const motion = matchMedia('(prefers-reduced-motion: reduce)')
const repo = 'https://github.com/movpushmov/aperture'
const api = 'https://api.github.com/repos/movpushmov/aperture/releases/latest'

const dialog = one('.lightbox')
const frame = one('.screenshot')
const gain = one('#gain')
const englishFrame = frame.getAttribute('src')
const englishTitle = document.title
const translated = all('[data-label], [data-alt]').map(element => {
  const attribute = element.hasAttribute('data-alt') ? 'alt' : 'aria-label'
  return [element, attribute, element.getAttribute(attribute), element.dataset.alt || element.dataset.label]
})

function applyLanguage(code) {
  document.documentElement.lang = code
  document.title = russian() ? 'Апертура — редактор астрофотографий' : englishTitle
  for (const button of all('[data-lang]')) {
    button.setAttribute('aria-pressed', String(button.dataset.lang === code))
  }
  for (const [element, attribute, en, ru] of translated) {
    element.setAttribute(attribute, russian() ? ru : en)
  }
  frame.setAttribute('src', russian() ? frame.dataset.ru : englishFrame)
  updateGain()
  updatePrimary()
}

for (const button of all('button[data-lang]')) {
  button.addEventListener('click', () => {
    const code = button.dataset.lang
    const url = new URL(location.href)
    url.searchParams.set('lang', code)
    try { localStorage.setItem('aperture-language', code) } catch {}
    if (location.protocol.startsWith('http')) history.replaceState(null, '', url)
    applyLanguage(code)
  })
}

const menu = one('.hamburger')
const navigation = one('#nav')
function toggleMenu(open) {
  menu.setAttribute('aria-expanded', String(open))
  navigation.toggleAttribute('data-open', open)
}
menu.addEventListener('click', () => toggleMenu(!navigation.hasAttribute('data-open')))
document.addEventListener('click', event => {
  if (!menu.contains(event.target)) toggleMenu(false)
})
document.addEventListener('keydown', event => {
  if (event.key === 'Escape' && navigation.hasAttribute('data-open')) {
    toggleMenu(false)
    menu.focus()
  }
})
matchMedia('(max-width: 780px)').addEventListener('change', () => toggleMenu(false))

const telescope = one('.telescope')
const channels = all('.channels button')
for (const [index, button] of channels.entries()) {
  button.addEventListener('click', () => {
    const channel = button.dataset.channel
    if (telescope.dataset.channel === channel) return
    telescope.dataset.channel = channel
    for (const option of channels) option.setAttribute('aria-pressed', String(button === option))
    if (!motion.matches) {
      one('.neg').animate?.([{ opacity: .72 }, { opacity: 1 }], { duration: 320, easing: 'ease-out' })
    }
  })
  button.addEventListener('keydown', event => {
    const next = { ArrowLeft: index - 1, ArrowRight: index + 1, Home: 0, End: channels.length - 1 }[event.key]
    if (next == null) return
    event.preventDefault()
    const option = channels[(next + channels.length) % channels.length]
    option.focus()
    option.click()
  })
}

const editor = one('.editor')
const tour = all('.tour button')
for (const button of tour) {
  button.addEventListener('click', () => {
    const active = editor.dataset.part === button.dataset.part
    if (active) delete editor.dataset.part
    else editor.dataset.part = button.dataset.part
    for (const option of tour) option.setAttribute('aria-pressed', String(!active && button === option))
    if (editor.getBoundingClientRect().top < 0) {
      editor.scrollIntoView({ block: innerWidth <= 780 ? 'start' : 'end' })
    }
  })
}
one('.fullscreen').addEventListener('click', () => {
  const image = frame.cloneNode()
  image.loading = 'eager'
  one('.full-image').replaceChildren(image)
  dialog.showModal()
  dialog.scrollLeft = 0
  dialog.scrollTop = 0
})
dialog.addEventListener('click', event => {
  if (event.target === dialog) dialog.close()
})

function updateGain() {
  const value = gain.valueAsNumber
  one('.sample-input img').style.filter = 'brightness(' + value + ')'
  one('#readout').textContent = value.toFixed(2).replace('.', russian() ? ',' : '.') + '×'
  gain.style.setProperty('--gain', value * 50 + '%')
}
gain.addEventListener('input', updateGain)
one('.reset').addEventListener('click', () => {
  gain.value = gain.defaultValue
  updateGain()
})
let copyTimeout
one('.copy').addEventListener('click', async () => {
  const status = one('.copy-status')
  const icon = one('.copy use')
  const source = one('.code code')
  clearTimeout(copyTimeout)
  try {
    await navigator.clipboard.writeText(source.textContent)
    status.textContent = russian() ? 'Скопировано' : 'Copied'
    icon.setAttribute('href', '#check')
  } catch {
    const range = document.createRange()
    range.selectNodeContents(source)
    const selection = window.getSelection()
    selection.removeAllRanges()
    selection.addRange(range)
    status.textContent = russian() ? 'Код выделен' : 'Code selected'
  }
  copyTimeout = setTimeout(() => {
    icon.setAttribute('href', '#copy')
    status.textContent = ''
  }, 2600)
})

// Links are always constructed from this repository and a stable, numeric
// version. The HTML already points to a verified build when the API is offline.
const get = one('#get')
const downloads = all('[data-file]')
const primary = one('#primary')
const suggested = {
  'Windows-x64': ['Windows', 'win'],
  'macOS-arm64': ['macOS', 'mac'],
  'Linux-x64': ['Linux', 'linux']
}
let system = ''

async function platform() {
  const ua = navigator.userAgent
  if (/Android|iPhone|iPad|Mobile|CrOS/i.test(ua) || (/Macintosh/.test(ua) && navigator.maxTouchPoints > 1)) return ''
  const data = navigator.userAgentData
  let cpu
  try { cpu = await data?.getHighEntropyValues(['architecture', 'bitness']) } catch {}
  const x64 = cpu?.architecture ? cpu.architecture === 'x86' && cpu.bitness === '64' : /x86_64|amd64|Win64|x64/i.test(ua)
  if (/Windows NT 10\./.test(ua) && x64) return 'Windows-x64'
  if (/Macintosh/.test(ua) && cpu?.architecture === 'arm' && cpu.bitness === '64') return 'macOS-arm64'
  // Do not offer a Debian package to other distributions.
  if (/Linux/.test(ua) && x64) return 'Linux-x64'
  return ''
}

function updatePrimary() {
  let file = null
  if (system && get.dataset.version) {
    const row = one('[data-system="' + system + '"]')
    const links = all('a[data-file]:not([hidden])', row)
    file = system === 'Linux-x64'
      ? links.find(link => link.dataset.file.endsWith('.zip'))
      : links[0]
  }
  const [name, icon] = file ? suggested[system] : ['Aperture', 'download']
  primary.href = file ? file.href : '#get'
  one('use', primary).setAttribute('href', '#' + icon)
  one('span', primary).textContent = (file
    ? (russian() ? 'Скачать для ' : 'Download for ')
    : (russian() ? 'Скачать ' : 'Download ')) + name
  if (file) primary.title = file.dataset.file
  else primary.removeAttribute('title')
}

function newer(version, current) {
  if (!current) return true
  const a = version.split('.').map(Number)
  const b = current.split('.').map(Number)
  for (let i = 0; i < 3; i++) {
    if (a[i] !== b[i]) return a[i] > b[i]
  }
  return false
}

function applyRelease(release) {
  if (release.draft !== false || release.prerelease !== false || !Array.isArray(release.assets)) return
  if (!/^v\d{1,5}\.\d{1,5}\.\d{1,5}$/.test(release.tag_name)) return
  const version = release.tag_name.slice(1)
  if (!newer(version, get.dataset.version)) return
  const available = new Set(release.assets
    .filter(asset => asset.state === 'uploaded' && asset.size > 0)
    .map(asset => asset.name))
  const names = downloads.map(link => link.dataset.file === 'SHA256SUMS'
    ? 'SHA256SUMS' : 'Aperture-' + version + '-' + link.dataset.file)
  if (!names.every(name => available.has(name))) return
  for (const [i, link] of downloads.entries()) {
    link.href = repo + '/releases/download/v' + version + '/' + names[i]
    link.hidden = false
  }
  get.dataset.version = version
  one('.version span').textContent = 'v' + version
  updatePrimary()
}

async function refreshRelease() {
  const signal = AbortSignal.timeout?.(6000)
  const response = await fetch(api, { credentials: 'omit', referrerPolicy: 'no-referrer', signal })
  if (response.ok) applyRelease(await response.json())
}

applyLanguage(document.documentElement.lang)
platform().then(detected => {
  system = detected
  updatePrimary()
})
refreshRelease().catch(() => { /* Keep the working links shipped with the page. */ })

// A single deterministic star field. No render loop, including while scrolling.
const sky = one('.sky')
function starField() {
  const width = sky.clientWidth
  const height = sky.clientHeight
  const scale = Math.min(2, window.devicePixelRatio || 1)
  const context = sky.getContext('2d')
  if (!context || !width || !height) return
  sky.width = Math.ceil(width * scale)
  sky.height = Math.ceil(height * scale)
  context.scale(scale, scale)
  let state = 7293
  const random = () => {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0
    return state / 4294967296
  }
  const count = Math.min(2100, width * height / 1020)
  for (let n = 0; n < count; n++) {
    const x = random() * width
    const y = random() * height
    const prominence = random() ** 4
    const faint = width > 780 ? x < width * .45 : y < height * .5
    const size = .25 + prominence * (faint ? .65 : .85)
    context.globalAlpha = (.17 + .65 * prominence) * (faint ? .5 : .94)
    context.fillStyle = ['#b4ccff', '#fff4eb', '#c5b2ff'][n % 3]
    context.beginPath()
    context.arc(x, y, size, 0, 2 * Math.PI)
    context.fill()
    if (prominence > .986 && (!faint || x / width < .07 || y / height > .8)) {
      const radius = random() * 6 + 4
      const light = context.createRadialGradient(x, y, 0, x, y, radius)
      light.addColorStop(0, '#fff')
      light.addColorStop(.25, '#baa3ff64')
      light.addColorStop(1, '#8e93ff00')
      context.fillStyle = light
      context.fillRect(x - radius, y - radius, radius * 2, radius * 2)
      context.fillRect(x - .4, y - radius, .8, radius * 2)
      context.fillRect(x - radius, y - .4, radius * 2, .8)
    }
  }
}
starField()
let redraw
window.addEventListener('resize', () => {
  clearTimeout(redraw)
  redraw = setTimeout(starField, 140)
})

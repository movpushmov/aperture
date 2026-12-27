// Choose the first supported language before painting the page.
(() => {
  const supported = code => code === 'ru' || code === 'en'
  const preferred = new URLSearchParams(location.search).get('lang')
  let saved
  try { saved = localStorage.getItem('aperture-language') } catch {}
  const system = (navigator.languages || [navigator.language])
    .map(code => code.toLowerCase().split('-')[0]).find(supported)
  document.documentElement.lang = [preferred, saved, system, 'en'].find(supported)
})()

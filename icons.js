const paths = {
  palette:'M22 12a10 10 0 1 0-10 10c3.5 0 4.3-2 3-4s0-3 2-3h2q3 0 3-3ZM7 12h.3m2-5h.3m5 0h.3m3 4h.3',
  back:'M15 4l-8 8 8 8',
  wifi:'M2 8a16 16 0 0 1 20 0M5 12a11 11 0 0 1 14 0M8 16a6 6 0 0 1 8 0M11.5 20h1',
  nodes:'M4 3h5v5H4ZM15 3h5v5h-5ZM9.5 16h5v5h-5ZM6.5 8v4h11V8M12 12v4',
  flask:'M8 3h8m-6 0v7l-7 10q0 1 1 1h16q1 0 1-1l-7-10V3M7 15h10',
  code:'M8 3Q5 3 5 6v4l-3 2 3 2v4q0 3 3 3M16 3q3 0 3 3v4l3 2-3 2v4q0 3-3 3M9 12h.1m3 0h.1m3 0h.1',
  copy:'M8 8h12v13H8ZM15 5V3H4v13h1',
  flag:'M5 22V3h14l-3 5 3 5H5',
  grid:'M3 3h7v7H3Zm11 0h7v7h-7ZM3 14h7v7H3Zm11 0h7v7h-7Z',
  eye:'M2 12Q12-3 22 12 12 27 2 12ZM15 12a3 3 0 1 1-6 0 3 3 0 1 1 6 0',
  compass:'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M16.4 7.6l-2.6 6.2-6.2 2.6 2.6-6.2Z',
  tunnel:'M12 18H8A6 6 0 0 1 8 6h8a6 6 0 0 1 0 12h-4ZM16 6a6 6 0 0 0 0 12',
  bolt:'M14 2 4 14h7l-1 8 10-12h-7Z',
  pin:'M20 10q0 5-8 12-8-7-8-12a8 8 0 1 1 16 0ZM15 10a3 3 0 1 1-6 0 3 3 0 1 1 6 0',
  chart:'M2 19 8 8l5 6 5-10 4 4',
  test:'M21.5 12a9.5 9.5 0 1 1-19 0 9.5 9.5 0 1 1 19 0M8.5 8h7M12 8v9',
  home:'M3 11 11 4q1-1 2 0l8 7m-16-1v9q0 1.5 1.5 1.5H10V14h4v6.5h3.5Q19 20.5 19 19v-9',
  folder:'M3 7V6q0-2 2-2h5l2 2h7q2 0 2 2v10q0 2-2 2H5q-2 0-2-2ZM3 9h18',
  pulse:'M2 12h5l3-8 4 16 3-8h5',
  gear:'M10 3h4l.6 2.2 2.1 1.2 2.2-.6 2 3.4-1.7 1.7v2.2l1.7 1.7-2 3.4-2.2-.6-2.1 1.2L14 21h-4l-.6-2.2-2.1-1.2-2.2.6-2-3.4 1.7-1.7v-2.2L3.1 9.2l2-3.4 2.2.6 2.1-1.2ZM15 12a3 3 0 1 1-6 0 3 3 0 1 1 6 0',
  sun:'M17 12a5 5 0 1 1-10 0 5 5 0 1 1 10 0M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1.4 1.4M19 19l-1.4-1.4M5 19l1.4-1.4M19 5l-1.4 1.4',
  moon:'M21 13A9.3 9.3 0 0 1 11 3a9.2 9.2 0 1 0 10 10Z',
  monitor:'M2 5q0-1 1-1h18q1 0 1 1v11q0 1-1 1H3q-1 0-1-1ZM8 21h8m-4-4v4',
  plus:'M12 5v14M5 12h14',x:'M6 6l12 12M18 6 6 18',
  scan:'M3 8V5q0-2 2-2h3m8 0h3q2 0 2 2v3m0 8v3q0 2-2 2h-3m-8 0H5q-2 0-2-2v-3M4 12h16',
  power:'M12 2v10M6.3 5.3a9 9 0 1 0 11.4 0',
  route:'M3 6h3q2 0 4 4l2 4q2 4 5 4h4m-3-3 3 3-3 3M3 18h3q2 0 3.4-3M13 9q1.4-3 4-3h4m-3-3 3 3-3 3',
  down:'M6 9l6 6 6-6',right:'M9 6l6 6-6 6',
  upload:'M12 20V4m-6 6 6-6 6 6',download:'M12 4v16m-6-6 6 6 6-6',
  search:'M18 10.5a7.5 7.5 0 1 1-15 0 7.5 7.5 0 1 1 15 0M16 16l5 5',
  speed:'M4 18a9.5 9.5 0 1 1 16 0ZM12 14l5-6M6 12h.6m10.8 0h.6M12 5v1M7.4 7.4l.4.4',
  sort:'M7 4v16l-4-4M17 20V4l4 4M7 20l4-4M17 4l-4 4',
  refresh:'M4 10a8 8 0 0 1 13.6-3.7L20 9M20 4v5h-5M20 14a8 8 0 0 1-13.6 3.7L4 15M4 20v-5h5',
  star:'m12 2.8 2.9 6 6.7 1-4.8 4.7 1.1 6.6-5.9-3.2-5.9 3.2 1.1-6.6-4.8-4.7 6.7-1Z',
  info:'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M12 11v5M12 8v.3',
  check:'M4.5 12.5 10 18 20 6.5',
  more:'M5 12h.1m6.9 0h.1m6.9 0h.1',
  layers:'m12 3 10 5-10 5L2 8ZM2 12l10 5 10-5M2 16l10 5 10-5',
  file:'M5 3h9l5 5v13H5ZM14 3v6h5m-11 4h8m-8 4h5',
  link:'M10 14a5 5 0 0 0 7 0l3-3a5 5 0 0 0-7-7l-2 2m3 4a5 5 0 0 0-7 0l-3 3a5 5 0 0 0 7 7l2-2',
  history:'M3 10a9 9 0 1 1 .8 6M3 5v5h5m4-3v6l3 2',
  shield:'M12 2q4 3 9 3 0 14-9 17Q3 19 3 5q5 0 9-3Zm-4 10 3 3 5-6',
  globe:'M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0M2 12h20M12 2C6 5 6 19 12 22 18 19 18 5 12 2Z',
  key:'M3 5h18v14H3Zm4 4h.1m3.2 0h.1m3.2 0h.1m3.2 0h.1M7 12h.1m3.2 0h.1m3.2 0h.1m3.2 0h.1M9 15h6',
  trash:'M3 6h18M10 3h4M6 6l1 15h10l1-15m-8 4v7m4-7v7',
  cloud:'M7 18a5 5 0 1 1 0-10 6 6 0 0 1 11.5 2A4 4 0 1 1 18 18z',
  bell:'M3 18q3-3 3-9a6 6 0 1 1 12 0q0 6 3 9H3ZM10 21h4',
  server:'M3 4h18v6H3zm0 10h18v6H3zM6 7h.5M6 17h.5',
  box:'m12 2 9 5v10l-9 5-9-5V7ZM3 7l9 5 9-5M12 12v10M7.5 4.5l9 5',
}
function icon(name,size=18,cls=''){
 return `<svg class="icon ${cls}" width="${size}" height="${size}" viewBox="0 0 24 24" aria-hidden="true" fill="none" stroke="currentColor" stroke-width="${name==='more'?3.5:1.7}" stroke-linecap="round" stroke-linejoin="round"><path d="${paths[name]}"/></svg>`
}
function flag(code){
 const star='<path d="M0-3 1-1 3-.9 1.4.7 1.8 2.5 0 1.5-1.8 2.5-1.4.7-3-.9-1-1Z"/>'
 const flags={
  JP:'<circle cx="18" cy="12" r="7" fill="#ce1039"/>',
  HK:'<path fill="#e32632" d="M0 0h36v24H0z"/>'+Array.from({length:5},(_,i)=>`<path fill="white" transform="rotate(${72*i} 18 12)" d="M18 12c-5-6 2-9 3-8-3 1 1 6-3 7q-1-1 0-4-2 2 0 5"/>`).join(''),
  SG:'<path fill="#ef334f" d="M0 0h36v12H0z"/><circle cx="7" cy="6" r="4.5" fill="white"/><circle cx="9" cy="6" r="4" fill="#ef334f"/><g fill="white">'+[0,72,144,216,288].map(d=>`<g transform="rotate(${d} 9.5 6) translate(9.5 3.6) scale(.29)">${star}</g>`).join('')+'</g>',
  US:'<path stroke="#ce2742" stroke-width="1.85" d="M0 1H36M0 4.7H36M0 8.4H36M0 12.1H36M0 15.8H36M0 19.5H36M0 23.2H36"/><path fill="#32488b" d="M0 0h16v13H0z"/><path stroke="white" stroke-width="1.2" stroke-dasharray="1.3 1.4" d="M1 2H16M2 4H16M1 6H16M2 8H16M1 10H16"/>',
  DE:'<path fill="#16191e" d="M0 0h36v8H0z"/><path fill="#ef263d" d="M0 8h36v8H0z"/><path fill="#ffcc25" d="M0 16h36v8H0z"/>',
  UK:'<path fill="#25448c" d="M0 0h36v24H0z"/><path stroke="white" stroke-width="5" d="m0 0 36 24M36 0 0 24"/><path stroke="#ce173a" stroke-width="2" d="m0 0 36 24M36 0 0 24"/><path stroke="white" stroke-width="8" d="M0 12h36M18 0v24"/><path stroke="#ce173a" stroke-width="5" d="M0 12h36M18 0v24"/>',
  NL:'<path fill="#c32c40" d="M0 0h36v8H0z"/><path fill="#2853aa" d="M0 16h36v8H0z"/>',
  FR:'<path fill="#25448c" d="M0 0h12v24H0z"/><path fill="#ef334f" d="M24 0h12v24H24z"/>'
 }
 const left=['US','SG'].includes(code)?2:6
 return flags[code]?`<span class="flag"><svg viewBox="${left} 0 24 24" aria-hidden="true">${flags[code]}</svg></span>`:icon('globe',18)
}

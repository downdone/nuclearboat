// Fixed desktop frame. Secondary pages replace only the content pane.
const subTitles={route:'全局路由',add:'添加节点',stats:'统计',grouping:'分组',scenes:'场景'}
let subpage='',returnY=0
function navigate(child){
 if(!subpage)returnY=$('.scroll').scrollTop
 subpage=child
 render(0)
}
function back(){
 const parent=['grouping','scenes'].includes(subpage)?'route':''
 subpage=parent
 render(parent?0:returnY)
}
const identities={a:'潜航',b:'双径',c:'声标'}
const brandPath=()=>prefs.identity==='a'?'assets/':'assets/'+prefs.identity+'/'
const lockup=()=>brandPath()+'lockup'+(prefs.theme==='dark'?'-dark':'')+'.svg'
function render(scrollY=$('.scroll')?.scrollTop||0){
 document.documentElement.dataset.theme=prefs.theme
 document.documentElement.dataset.identity=prefs.identity
 document.querySelector('link[rel=icon]').href=brandPath()+'app.svg'
 document.body.classList.toggle('roomy',!!prefs.roomy)
 const title=subTitles[subpage]||[ 'nuclearboat','配置','数据','设置'][page]
 const left=subpage?ib('back','back','返回'):''
 const right=subpage?(subpage==='add'?'<button class="save" data-do="save" disabled>保存</button>':''):page<2?ib(page?'newConfig':'add','plus',page?'添加配置':'添加节点'):''
 const view={route:routePage,stats:statsPage,add:addPage,grouping:groupsPage,scenes:scenesPage}[subpage]||[home,profiles,dataPage,settings][page]
 app.innerHTML=`<aside><nav>${pages.map(([i,t],n)=>`<button data-do="page:${n}" ${page===n?'aria-current="page"':''}>${icon(i,19)}${t}</button>`).join('')}</nav>
 </aside>
 <main><header>${left}<h1>${title==='nuclearboat'?'<img src="'+lockup()+'" alt="nuclearboat">':title}</h1>${right}</header><div class="scroll"><div class="content">${view()}</div></div></main>`
 if($('#groups'))renderRows()
 if(subpage==='add')validateDraft()
 $('.scroll').scrollTop=scrollY
}
function home(){
 if(!nodes.length&&!direct()&&!networkDown)return welcome()
 const status=statusText()
 const label=direct()?'直连':(pending||current)?.name||'添加订阅'
 return `<div class="card session">
 ${recovery()||`<div class="connection ${online?'online':''}"><button class="target" data-do="${current||direct()?'connection':'focusURL'}" title="${esc(label)} · ${status}">${icon('power',18)}<span class="trim">${esc(label)}</span></button>
 <button class="linkSwitch" role="switch" aria-checked="${online}" aria-label="${networkDown?(resumeWanted?'取消重连':'联网后重连'):resumeAt?'立即恢复':pending?'取消连接':online?'断开连接':'连接'}" data-do="power"><span aria-live="polite">${pending?status:''}</span><span class="switch ${pending?'busy':''}"></span></button></div>`}
 ${line('route','compass','全局路由',effectiveRoute())}
 ${!nodes.length?'</div>'+welcome():`<div class="testLine"><button class="target" data-do="test">${icon('speed',18)}连通性测试</button><span class="muted" role="status">${testing==='all'?'测试中…':''}</span>${ib('method','test','测试方法 · '+prefs.method)}</div></div>
 <div class="toolstrip">${searching?`<div class="search">${icon('search',15)}<input id="query" aria-label="搜索节点" placeholder="名称、协议或订阅" value="${esc(query)}">${ib('search','x','关闭搜索')}</div>`:''}
 ${favorites?btn('favorites','仅收藏 ×'):''}
 ${ib('sort','sort','排序',sort?'accent':'')}${ib('search','search','搜索节点 (Ctrl+F)')}${ib('refreshAll','refresh','更新所有订阅',refreshing?'spin':'')}${ib('more','more','更多操作')}</div>
 <div id="groups"></div>`}`
}
function delay(n){
 if(testing==='all'||testing===n.id)return '<span class="muted">测试中…</span>'
 if(n.ms===undefined)return '<span class="muted">未测</span>'
 return n.ms?'<span class="'+(n.ms>=250?'slow':'good')+'">'+n.ms+' ms</span>':'<span class="bad">超时</span>'
}
function renderRows(){
 if(!$('#groups'))return
 const hits=nodes.filter(n=>(!favorites||n.fav)&&[n.name,n.protocol,n.code,n.group].join(' ').toLowerCase().includes(query.trim().toLowerCase()))
 $('#groups').innerHTML=groups.map((group,i)=>{
 const list=hits.filter(n=>n.group===group)
 if(!list.length)return ''
 const hidden=closed.has(group)&&!query
 if(sort===1)list.sort((a,b)=>(a.ms||Infinity)-(b.ms||Infinity))
 if(sort===2)list.sort((a,b)=>a.name.localeCompare(b.name,'zh-CN'))
 return `<div class="card group"><div class="grouphead">
 <button class="select" data-do="fold:${i}" aria-expanded="${!hidden}">${icon(hidden?'right':'down',18)}<span class="node"><span class="trim">${esc(group)}</span><small class="trim">${group==='本地节点'?list.length+' 个节点':esc(updates[group])}</small></span></button>
 ${group===invalidSource?'<button class="bad repair" data-do="fix:'+i+'">更新失败</button>':''}${group==='本地节点'?'':ib('refresh:'+i,'refresh','更新此订阅',refreshing==='all'||refreshing===group?'spin':'')}${ib('group:'+i,'info','分组详情')}</div>
 ${hidden?'':list.map(n=>{
 const picked=current===n
 return `<div class="row ${picked?'picked':''}"><button class="select" data-do="pick:${n.id}" title="${esc(n.name)} · ${transport(n)}" aria-pressed="${picked}">${flag(n.code)}
 <span class="node"><span class="trim">${esc(n.name)}</span><small class="trim">${transport(n)}</small></span>${picked?check():''}</button>
 <button class="latency" data-do="test:${n.id}" title="测试此节点">${delay(n)}</button>${ib('detail:'+n.id,'info','节点详情 · '+n.name)}</div>`
 }).join('')}</div>`
 }).join('')||`<div class="empty card">${nodes.length?'没有匹配的节点':'还没有节点'}${nodes.length?btn('reset','清除筛选'):btn('add','添加节点','plus','primary')}</div>`
}
function transport(n){
 const suffix={Shadowsocks:' / HTTP',VLESS:' / XTLS-RPRX-VISION / UDP',Trojan:' / TLS / UDP'}
 return esc(n.protocol.toUpperCase()+(n.code?suffix[n.protocol]||'':''))
}
function profiles(){
 const files=configs.map((c,i)=>`<div class="file"><button class="select" data-do="config:${i}" aria-pressed="${i===config}"><i class="${i===defaultFile?'dot':''}"></i><span class="node"><span class="trim">${esc(c)}</span><small class="trim">${esc(fileMeta[i])}</small></span>${i===config?check():''}</button>${ib('file:'+i,'info','配置详情 · '+c)}</div>`).join('')
 return section('',line('restore','history','恢复默认配置')+line('import','cloud','导入…')+line('try','flask','测试规则'))+
 section('本地文件',files)
}
function routePage(){
 return section('',toggle('fallback','','启用回退'))+
 section('全局路由',modes.map((t,i)=>option('mode:'+i,t,i===mode)).join(''))+
 section('设置',line('grouping','','分组')+line('scenes','','场景设置',sceneNames[scene]))
}
function groupsPage(){
 return section('回退范围',groups.map((g,i)=>option('pool:'+i,g,i===pool)).join('')+option('pool:-1','当前节点所在分组',pool===-1))
}
function scenesPage(){
 return section('模拟当前网络',sceneNames.map((s,i)=>option('scene:'+i,s,i===scene)).join(''))+
 section('场景策略',line('policy','route',sceneNames[scene],modes[policies[scene]]))
}
function dataPage(){
 return section('日志',line('retention','history','自动删除',prefs.retention)+line('logs:0','layers','代理')+line('logs:1','flag','DNS'))+
 section('服务器节点',toggle('overwrite','copy','覆盖现有')+toggle('rename','file','自动重命名')+line('batch','download','导入节点…')+line('export','upload','导出节点')+line('clear','trash','删除所有节点'))+
 section('统计',line('stats','chart','统计'))+section('局域网',line('transfer','monitor','设备传输'))
}
function settings(){
 return section('',line('language','globe','语言',prefs.language))+
 section('高级',line('method','flag','延迟测试方法',prefs.method))+
 section('更新',line('fileUpdate','folder','配置',prefs.fileUpdate)+line('update','link','订阅',prefs.update)+line('geoUpdate','globe','GeoLite2 数据库',prefs.geoUpdate))+
 section('其他',toggle('alert','bell','VPN 提醒')+toggle('soft','route','温和策略机制')+toggle('exclude','compass','排除路由 0.0.0.0/31')+line('about','info','关于 nuclearboat'))
}
function statsPage(){
 const [down,up,h]=period?['38.6','4.16',[24,67,37,47,40,90,56]]:['2.48','0.29',[6,3,2,4,7,3,9,22,45,33,16,9,38,56,28,34,22,32,62,54,70,39,27,45]]
 return `<div class="card stats"><div class="between"><h2>流量统计</h2><div class="seg">${['今日','近 7 天'].map((t,i)=>option('period:'+i,t,i===period)).join('')}</div></div>
 <div class="totals"><div>${icon('download')}下载<strong>${down} GB</strong></div><div>${icon('upload')}上传<strong>${up} GB</strong></div></div>
 <div class="chart" aria-label="示例流量分布">${h.map((v,i)=>`<div style="height:${v}%"><span style="height:${5+(i%4)*3}%"></span></div>`).join('')}</div>
 <div class="between hint">${(period?['6 天前','5 天前','4 天前','3 天前','2 天前','昨天','今天']:['00:00','06:00','12:00','18:00','24:00']).map(t=>'<span>'+t+'</span>').join('')}</div></div>`
}
const protocols=['Subscribe','Shadowsocks','VLESS','Trojan','SOCKS5','HTTP']
const tristate=['默认','开启','关闭']
let draft={}
function addPage(){
 const isSub=draft.protocol==='Subscribe'
 const field=(key,label,placeholder='可选',type='text')=>`<label class="field"><span>${label}</span><input autocomplete="off" data-field="${key}" type="${type}" id="${key}" maxlength="${key==='secret'?128:1000}" value="${esc(draft[key]||'')}" placeholder="${placeholder}">${key==='secret'?ib('reveal','eye','显示或隐藏密码'):''}</label>`
 const drop=(key,label,opts=tristate)=>`<label class="field"><span>${label}</span><select data-field="${key}" id="${key}">${opts.map(t=>'<option '+(t===draft[key]?'selected':'')+'>'+t+'</option>').join('')}</select></label>`
 const fields=isSub?field('url','订阅链接','演示用，请勿输入真实凭据'):field('host','服务器','必填')+field('port','端口','1–65535','number')
 const advanced=drop('transport','UDP 转发')+drop('insecure','允许不安全')+drop('quick','TCP 快速打开')+
 (isSub?field('limit','最大值','可选，最多导入的节点数','number')+field('agent','用户代理')+field('filter','过滤','只保留名称包含此文本的节点'):'')
 const optionsButton='<button class="line" type="button" aria-expanded="'+!!draft.advanced+'" data-do="advanced">'+icon('gear',18)+'<span class="grow">高级选项</span>'+icon(draft.advanced?'down':'right',15)+'</button>'
 return section('',drop('protocol','类型',protocols))+
 section('',fields+field('remark','备注')+field('secret','密码','可选，最多 128 个字符','password'))+
 '<p id="draftError" class="bad" role="status"></p>'+
 section('',line('example','file','填入示例')+optionsButton+(draft.advanced?advanced:''))+
 section('',line('scan','scan','扫描二维码')+line('batch','download','从文件导入'))
}
function validateDraft(){
 const valid=draft.protocol==='Subscribe'?validURL(draft.url)&&(!draft.limit||/^[1-9][0-9]*$/.test(draft.limit)):
 !!draft.host&&/^[\w.-]+$/.test(draft.host)&&/^\d+$/.test(draft.port)&&+draft.port>0&&+draft.port<=65535
 $('.save').disabled=!valid
 const message=draft.protocol==='Subscribe'
 ?draft.url&&!validURL(draft.url)?'请输入以 https:// 或 http:// 开头的完整订阅链接。':draft.limit&&!/^[1-9][0-9]*$/.test(draft.limit)?'高级选项中的最大值需要填写正整数。':''
 :draft.host&&!valid?'请检查服务器地址和端口，端口范围为 1–65535。':''
 $('#draftError').textContent=message
}
document.addEventListener('input',e=>{
 const k=e.target.dataset.field
 if(!k)return
 draft[k]=e.target.value
 if(k==='protocol')render()
 else validateDraft()
})

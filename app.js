const $=s=>document.querySelector(s)
const app=$('#app'),sheet=$('#sheet'),notice=$('#notice')
const pages=[['home','首页'],['folder','配置'],['pulse','数据'],['gear','设置']]
const modes=['配置','代理','直连','场景']
const sceneNames=['公共 Wi-Fi','家庭 Wi-Fi','办公网络']
const policies=[1,2,0]
const startNodes=[
 ['JP','日本 三网优化 IEPL 专线 03','Shadowsocks',32,true],
 ['HK','香港 BGP 中转 01','VLESS',18,true],
 ['HK','香港 BGP 中转 02','VLESS',21],
 ['JP','日本 BGP 中转 01','VLESS',42],
 ['SG','新加坡 BGP 中转 01','VLESS',56],
 ['SG','新加坡 BGP 中转 02','VLESS',59],
 ['US','美国 BGP 中转 01','VLESS',null],
 ['US','美国 洛杉矶专线 02','Trojan',146],
 ['JP','日本 大阪专线 02','Shadowsocks',43],
 ['UK','英国 伦敦专线 01','Trojan',212],
 ['DE','德国 法兰克福专线 01','Shadowsocks',null],
 ['NL','荷兰 阿姆斯特丹 01','VLESS',185],
 ['FR','法国 巴黎 01','Trojan',163],
 ['JP','日本 东京 04','Shadowsocks',41],
 ['HK','香港 九龙 03','Trojan',23],
 ['US','美国 西雅图 03','Trojan',152],
 ['SG','新加坡 03','Trojan',60],
 ['DE','德国 法兰克福 02','VLESS',185]
]
let defaultFile=0,refreshing='',pool=-1
const fileMeta=['2026-10-17 14:32:52  ·  102.4 KB','2026-10-17 09:18:05  ·  38.2 KB']
let serial=0
function node([code,name,protocol,ms,fav=false],group){
 return {code,name,protocol,ms,fav,group,id:++serial}
}
const initialGroup='Pacific Network'
let nodes=startNodes.map(n=>node(n,initialGroup))
let groups=[initialGroup], updates=Object.assign(Object.create(null),{[initialGroup]:'2026-10-17 21:33:10'}), closed=new Set()
let page=0,current=nodes[0],online=true,pending=null,connectionTask,started=Date.now()-2538000
let query='',searching=false,sort=0,favorites=false,testing=false,mode=0,scene=0
let configs=['default.conf','work.conf'],config=0,period=0
const prefs={identity:'a',theme:'dark',method:'TCP',fallback:false,notify:false,roomy:false,language:'默认',overwrite:false,rename:false,fileUpdate:'手动',geoUpdate:'每周',soft:true,lan:true,udp:true,fast:false,update:'每天',retention:'7 天'}
if(!exercise)try{Object.assign(prefs,JSON.parse(localStorage.getItem('nuclearboat.prefs')||'{}'))}catch{}
const previewParams=new URLSearchParams(location.search)
if(Object.hasOwn(identities,previewParams.get('vi')))prefs.identity=previewParams.get('vi')
if(!Object.hasOwn(identities,prefs.identity))prefs.identity='a'
if(['dark','light'].includes(previewParams.get('theme')))prefs.theme=previewParams.get('theme')
let logs=[['代理','已连接日本 三网优化 IEPL 专线 03','10:24:18'],['DNS','解析成功 · example.org','10:24:17'],['代理','已加载 default.conf','10:24:16']]
const esc=v=>String(v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]))
const ib=(action,name,label,cls='')=>`<button type="button" class="ib ${cls}" title="${esc(label)}" aria-label="${esc(label)}" data-do="${action}">${icon(name)}</button>`
const btn=(action,label,name='',cls='')=>`<button type="button" class="btn ${cls}" data-do="${action}">${name?icon(name):''}${label}</button>`
const line=(action,name,label,value='',sub='')=>`<button class="line" type="button" data-do="${action}">${name?icon(name,18):''}<span class="grow">${label}${sub?'<small>'+sub+'</small>':''}</span><span class="value">${value}</span>${icon('right',15)}</button>`
const toggle=(key,name,label,sub='')=>`<button type="button" class="line" role="switch" aria-checked="${prefs[key]}" data-do="pref:${key}">${name?icon(name,18):''}<span class="grow">${label}${sub?'<small>'+sub+'</small>':''}</span><span class="switch"></span></button>`
const section=(title,content)=>`<section>${title?'<h3>'+title+'</h3>':''}<div class="card">${content}</div></section>`
const check=()=>icon('check',18,'tick')
function option(action,title,selected,sub=''){
 return `<button type="button" class="line ${selected?'chosen':''}" data-do="${action}" aria-pressed="${selected}"><span class="grow">${esc(title)}${sub?'<small>'+esc(sub)+'</small>':''}</span>${selected?check():''}</button>`
}
const direct=()=>(mode===3?policies[scene]:mode)===2
const now=()=>new Date().toTimeString().slice(0,8)
const log=(s)=>logs.unshift(['代理',s,now()])
function time(){
 let t=Math.floor((Date.now()-started)/1000)
 return [Math.floor(t/3600),Math.floor(t/60)%60,t%60].map(n=>String(n).padStart(2,'0')).join(':')
}
let timer
function toast(message){
 clearTimeout(timer)
 const el=sheet.open?$('#message'):notice
 el.textContent=message
 timer=setTimeout(()=>el.textContent='',2700)
}
function save(){
 if(exercise)return
 try{localStorage.setItem('nuclearboat.prefs',JSON.stringify(prefs))}catch{}
}
function modal(title,content,footer=''){
 notice.textContent=''
 sheet.innerHTML=`<div class="dialogHead"><h2 id="sheetTitle">${title}</h2>${ib('close','x','关闭')}</div><div class="inner">${content}<div id="message" role="status"></div></div>${footer?'<div class="actions">'+footer+'</div>':''}`
 if(!sheet.open)sheet.showModal()
 sheet.querySelector('input:not([type=file])')?.focus()
}
function done(msg=''){
 sheet.close()
 render()
 if(msg)toast(msg)
}
const actions=(action,text='保存',cls='primary')=>btn('close','取消')+btn(action,text,'',cls)
const note=text=>'<p class="hint">'+text+'</p>'
const input=(id,label,placeholder='',value='',type='text')=>`<label>${label}<input id="${id}" type="${type}" maxlength="180" autocomplete="off" placeholder="${esc(placeholder)}" value="${esc(value)}"></label>`
const select=(id,label,opts)=>`<label>${label}<select id="${id}">${opts.map(t=>'<option>'+t+'</option>').join('')}</select></label>`
function choices(title,key,opts){
 modal(title,opts.map((t,i)=>option('choice:'+key+':'+i,t,t===prefs[key])).join(''))
}
const cycles=['手动','每 6 小时','每天','每周']
const options={method:['TCP','HTTP','ICMP'],retention:['24 小时','7 天','30 天','关闭'],update:cycles,fileUpdate:cycles,geoUpdate:cycles,language:['默认','简体中文']}
const val=id=>$('#'+id).value.trim()
function validURL(url){
 try{return /^https?:\/\//i.test(url)&&!!new URL(url).hostname}catch{return false}
}
function unique(s,list){
 if(!list.includes(s))return s
 let i=2
 while(list.includes(s+' ('+i+')'))i++
 return s+' ('+i+')'
}
function resetFilter(){query='';searching=false;favorites=false}
function stamp(){
 const d=new Date()
 return [d.getFullYear(),String(d.getMonth()+1).padStart(2,'0'),String(d.getDate()).padStart(2,'0')].join('-')+' '+now()
}
function showNodes(){
 page=0
 subpage=''
 draft={}
 resetFilter()
 sheet.close()
 render(0)
}
function insert(){
 if($('.save')?.disabled)return
 const first=!nodes.length
 let group='本地节点',list
 const name=draft.remark?.trim()
 if(draft.protocol==='Subscribe'){
 group=unique(name||new URL(draft.url).hostname,[...groups,'本地节点'])
 list=sampleSubscription
 .filter(n=>!draft.filter||n[1].includes(draft.filter)).slice(0,+draft.limit||2).map(n=>node(n,group))
 if(!list.length){draft.advanced=true;render();$('#filter').focus();return toast('过滤后没有节点，请修改过滤条件')}
 updates[group]=stamp()
 }else{
 list=[node(['',name||draft.host,draft.protocol,68],group)]
 }
 for(const item of list){
 item.udp=draft.transport||'默认'
 item.tcp=draft.quick||'默认'
 }
 if(pool>=0)pool=[group,...groups.filter(g=>g!==group)].indexOf(groups[pool])
 groups=[group,...groups.filter(g=>g!==group)]
 closed.delete(group)
 nodes.unshift(...list)
 current??=list[0]
 showNodes()
 if(!first)toast('已添加 '+list.length+' 个节点')
}
const best=n=>bestIn(groups[pool]||n?.group)
function cancelAttempt(){
 clearTimeout(connectionTask)
 pending=null
}
function connect(n,retry=false){
 if(networkDown)return toast('网络离线，请先恢复网络')
 if(!n&&!direct())return run('add')
 cancelResume()
 cancelAttempt()
 const failed=!retry&&!direct()&&!n.ms
 if(failed){
 const alt=prefs.fallback&&best(n)
 if(!alt){
 log(n.name+' 连接超时')
 return modal('连接超时',note(esc(n.name)+' 暂时不可用。'+(online?'当前连接保持不变。':'请切换节点后重试。')),btn('route','设置自动回退')+btn('close','知道了','','primary'))
 }
 n=alt
 }
 const prior=online&&!direct()&&current!==n?current:null
 pending=n||{name:'直连'}
 render()
 connectionTask=setTimeout(()=>{
 if(retry)n.ms=32
 if(!online) started=Date.now()
 online=true;pending=null;current=n;interrupted=null;previousNode=prior
 if(failed)log('已自动回退至 '+n.name)
 log(direct()?'已启用直连':'已连接'+n.name)
 render()
 if(failed)toast('已回退至 '+n.name)
 },540)
}
function changeRoute(nextMode,nextScene,wasDirect=direct()){
 cancelAttempt()
 mode=nextMode
 scene=nextScene
 if(direct())interrupted=null
 if(wasDirect&&!direct()&&online&&!current?.ms){
   const alternative=current&&prefs.fallback&&best(current)
   if(alternative)current=alternative
   else {online=false;interrupted=current||null}
   log(online?'已回退至 '+current.name:'无可用目标，已断开')
 }
 log('路由切换至'+effectiveRoute())
 render()
 if(!direct()&&!current?.ms&&!interrupted)toast('请在首页选择可用节点后连接。')
}
function measure(item){
 if(networkDown)return toast('网络离线，已保留上次测速结果')
 if(testing)return
 if(!nodes.length)return toast('请先添加节点')
 testing=item?item.id:'all'
 if($('#groups'))render()
 setTimeout(()=>{
 for(const n of item?[item]:nodes)if(n.ms)n.ms=Math.max(6,n.ms+Math.floor(Math.random()*13)-6)
 testing=false
 if($('#groups'))render()
 },700)
}
function rules(idx=config){
 const r=[['.local','直连']]
 if(idx===1)r.push(['.office.example','直连'])
 if(idx===0)r.push(['.cn','直连'])
 return [...r,['其他域名','代理']]
}
function removeGroup(g){
 const all=!g
 cancelAttempt()
 nodes=all?[]:nodes.filter(n=>n.group!==g)
 groups=all?[]:groups.filter(n=>n!==g)
 pool=-1
 if(all||g===invalidSource)invalidSource=null
 if(!nodes.includes(current)){current=nodes[0];online=false;interrupted=null;cancelResume()}
 previousNode=null
 resetFilter()
 done('已删除'+(all?'全部节点':'分组'))
}
function run(action){
 const [key,id,sub]=action.split(':'),i=Number(id),n=nodes.find(n=>n.id===i),g=groups[i]
 switch(key){
 case 'page':page=i;subpage='';draft={};return render(0)
 case 'close':return sheet.close()
 case 'back':draft={};return back()
 case 'focusURL':return quickImport()
 case 'advanced':draft.advanced=!draft.advanced;return render()
 case 'power':
 if(!current&&!direct()&&!subpage&&page===0)return quickImport()
 if(networkDown){resumeWanted=!resumeWanted;break}
 if(resumeAt)return resumeSession()
 if(interrupted&&!pending)return run('retryNode')
 if(pending)cancelAttempt()
 else if(online){online=false;log('已断开连接')}
 else return connect(current)
 break
 case 'pick':
 if(interrupted)return n===interrupted?run('retryNode'):connect(n)
 if(n===current&&!pending)return
 if(online&&!direct())return connect(n)
 cancelAttempt();current=n;break
 case 'theme':prefs.theme=prefs.theme==='light'?'dark':'light';save();break
 case 'keys':return modal('快捷键',[['连接或断开','Ctrl + Enter'],['搜索节点','Ctrl + F'],['添加节点','Alt + N'],['全部测速','Alt + T'],['切换页面','Alt + 1 – 4'],['关闭弹窗或搜索','Esc']].map(([a,b])=>'<div class="line between">'+a+'<kbd>'+b+'</kbd></div>').join(''))
 case 'search':searching=!searching;query='';render();$('#query')?.focus();return
 case 'favorites':favorites=!favorites;break
 case 'fav':n.fav=!n.fav;return renderRows()
 case 'fold':if(query){resetFilter();closed.add(g)}else closed.has(g)?closed.delete(g):closed.add(g);break
 case 'test':return measure(n)
 case 'sort':return modal('节点排序',['订阅顺序','延迟从低到高','名称'].map((s,k)=>option('order:'+k,s,sort===k)).join(''))
 case 'order':sort=i;return done()
 case 'reset':resetFilter();break
 case 'refreshAll':case 'refresh':{
 if(networkDown)return toast('网络离线，已保留原订阅')
 if(refreshing)return
 const targets=(g?[g]:groups).filter(x=>x!=='本地节点')
 if(!targets.length)return toast('没有可更新的订阅')
 refreshing=g||'all'
 render()
 setTimeout(()=>{for(const key of targets)if(groups.includes(key)&&key!==invalidSource)updates[key]=stamp()
 if(invalidSource&&targets.includes(invalidSource))toast('订阅地址已失效，已保留原节点')
 refreshing='';if($('#groups'))render()},600)
 return
 }
 case 'group':return modal('分组管理',input('rename','分组名称','',g)+note(nodes.filter(n=>n.group===g).length+' 个节点'+(updates[g]?' · '+updates[g]:''))+(g==='本地节点'?'':btn('remove:'+i,'删除分组','trash','danger')),g==='本地节点'?btn('close','完成'):actions('rename:'+i))
 case 'rename':{
 const name=val('rename')
 if(name===g)return done()
 if(!name||groups.includes(name)||name==='本地节点')return toast('请填写未使用的分组名称')
 if(invalidSource===g)invalidSource=name
 if(closed.delete(g))closed.add(name);groups[i]=name;updates[name]=updates[g];nodes.forEach(n=>{if(n.group===g)n.group=name})
 return done()
 }
 case 'detail':return modal('节点详情','<h3>'+esc(n.name)+'</h3>'+[['分组',n.group],['协议',transport(n)],['延迟',n.ms?n.ms+' ms':'超时'],['UDP 转发',n.udp||'跟随全局'],['TCP 快速打开',n.tcp||'跟随全局']].map(([t,v])=>'<div class="line between">'+t+'<span class="value">'+esc(v)+'</span></div>').join(''),btn('favDetail:'+i,n.fav?'取消收藏':'收藏','star')+btn('pickDetail:'+i,'选择节点','','primary'))
 case 'favDetail':n.fav=!n.fav;return done()
 case 'pickDetail':sheet.close();return run('pick:'+i)
 case 'route':sheet.close();return navigate('route')
 case 'mode':return changeRoute(i,scene)
 case 'pref':prefs[id]=!prefs[id];
 if(id==='fallback'&&prefs.fallback&&interrupted&&!pending){save();return connect(interrupted)}
 if(prefs[id]&&['overwrite','rename'].includes(id))prefs[id==='rename'?'overwrite':'rename']=false
 save();render();if(sheet.open)refreshDialog(id);return
 case 'add':if(page!==0){page=0;subpage='';render(0)}draft={protocol:'Subscribe',port:'443'};sheet.close();return navigate('add')
 case 'example':Object.assign(draft,draft.protocol==='Subscribe'?{url:'https://example.org/subscribe',remark:'备用订阅'}:{host:'node.example.org',remark:'本地测试节点',port:'443'});return render()
 case 'save':return insert()
 case 'config':config=i;log('已加载 '+configs[i]);toast('已启用 '+configs[i]);break
 case 'restore':return modal('恢复默认配置',note('将重新启用 '+esc(configs[defaultFile])+'，保留已导入的文件。'),actions('default','恢复'))
 case 'default':config=defaultFile;return done('已恢复默认配置')
 case 'rules':return modal('分流规则',note(esc(configs[id?i:config])+' · 自上而下匹配')+rules(id?i:config).map(([s,t])=>'<div class="line between">'+s+'<span>'+t+'</span></div>').join(''),(!id||i===config)?btn('try','测试规则','','primary'):'')
 case 'try':return testRule()
 case 'evaluate':return evaluate()
 case 'period':period=i;break
 case 'logs':{
 const type=i?'DNS':'代理'
 return modal(type+' 日志',logs.filter(l=>l[0]===type).map(l=>'<div class="line between"><span>'+esc(l[1])+'</span><small>'+l[2]+'</small></div>').join('')||note('暂无日志'),btn('erase:'+i,'清空日志','trash','danger'))
 }
 case 'erase':return modal('清空日志',note('清空本次演示的'+(i?'DNS':'代理')+'日志？'),actions('purge:'+i,'清空','danger'))
 case 'purge':logs=logs.filter(l=>l[0]!== (i?'DNS':'代理'));return done('已清空日志')
 case 'clear':case 'remove':return modal(g?'删除分组':'删除所有节点',note('将移除'+(g?'「'+esc(g)+'」内的':'')+'全部节点。若包含当前节点，将同时断开连接。刷新原型可恢复。'),actions('delete:'+(id||'all'),'删除','danger'))
 case 'delete':return removeGroup(g)
 case 'export':{
 const a=document.createElement('a')
 a.href=URL.createObjectURL(new Blob([JSON.stringify(nodes.map(({name,protocol,group})=>({name,protocol,group})),null,2)],{type:'application/json'}))
 a.download='nuclearboat-demo.json';a.click();setTimeout(()=>URL.revokeObjectURL(a.href),1000)
 return toast('仅导出节点名称、协议和分组')
 }
 case 'choice':prefs[id]=options[id][+sub];save();return done()
 default:return extraAction(key,id,i)
 }
 render()
}
document.addEventListener('click',e=>{
 const action=e.target.closest('[data-do]')?.dataset.do
 if(action)run(action)
 if(e.target===sheet){
 const r=sheet.getBoundingClientRect()
 if(e.clientX<r.left||e.clientX>r.right||e.clientY<r.top||e.clientY>r.bottom)sheet.close()
 }
})
document.addEventListener('input',e=>{
 if(e.target.id==='query'){query=e.target.value;renderRows()}
 
})
document.addEventListener('keydown',e=>{
 if(e.isComposing)return
 if(sheet.open){
 if(e.key==='Enter'&&e.target.id==='domain'){e.preventDefault();return evaluate()}
 if(e.key==='Enter'&&e.target.tagName==='INPUT'&&e.target.type!=='file')sheet.querySelector('.actions .primary')?.click()
 return
 }
 
 const k=e.key.toLowerCase()
 if((e.ctrlKey||e.metaKey)&&['f','enter'].includes(k)){
 e.preventDefault()
 if(k==='f'){page=0;draft={};subpage='';searching=true;render(0);$('#query')?.select();if(!nodes.length)quickImport();return}
 run({enter:'power',n:'add',t:'test'}[k])
 }else if(e.altKey&&['n','t'].includes(k)){e.preventDefault();run(k==='n'?'add':'test')}
 else if(e.altKey&&/^[1-4]$/.test(k)){e.preventDefault();run('page:'+(+k-1))}
 else if(e.key==='Escape'){if(subpage)run('back');else if(searching)run('search')}
})
setInterval(()=>{if(online&&$('time'))$('time').textContent=time()},1000)
setupDemo()
render()

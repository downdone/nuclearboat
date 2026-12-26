// Local simulation state. A selected node, a running session and a pending attempt are independent.
let networkDown=false,resumeWanted=false,interrupted=null,invalidSource=null
let resumeAt=0,resumeTask,previousNode=null
function statusText(){
 if(networkDown)return '网络离线'
 if(pending)return online?'切换中':'连接中'
 if(resumeAt)return '已暂停'
 if(interrupted)return '连接中断'
 if(online)return direct()?'直连中':'已连接'
 return '未连接'
}
function effectiveRoute(){
 return mode===3?sceneNames[scene]+' · '+modes[policies[scene]]:modes[mode]
}
function recovery(){
 if(networkDown)return line('recover','wifi','网络离线','恢复网络')
 if(resumeAt)return line('recover','history','已暂停至 '+new Date(resumeAt).toTimeString().slice(0,8),'恢复连接')
 if(interrupted&&!pending&&!direct())return line('recover','pulse','连接中断','重新连接')
 return ''
}
function recoveryOptions(){
 if(networkDown)return modal('网络离线',note(resumeWanted?'联网后将重新连接。':'自动重连已取消。'),(resumeWanted?btn('stopResume','取消重连'):'')+btn('restoreNet','模拟联网','','primary'))
 if(resumeAt)return modal('已暂停',note('将在 '+new Date(resumeAt).toTimeString().slice(0,8)+' 恢复连接。'),btn('stopResume','取消恢复')+btn('resume','立即恢复','','primary'))
 if(!interrupted)return
 const alt=best(interrupted)
 modal('当前节点超时',note(alt?'可切换至 '+esc(alt.name)+' · '+alt.ms+' ms':'分组内暂无可用节点。'),btn('retryNode','重试原节点')+(alt?btn('rescue:'+alt.id,'切换并连接','','primary'):''))
}
function cancelResume(){
 clearTimeout(resumeTask)
 resumeAt=0
 resumeWanted=false
}
function pauseSession(){
 if(!online||pending)return
 online=false
 resumeAt=Date.now()+300000
 log('暂停连接 5 分钟')
 resumeTask=setTimeout(resumeSession,300000)
 done()
}
function resumeSession(){
 if(!resumeAt)return
 cancelResume()
 connect(current)
}
function bestIn(group){
 return nodes.filter(n=>n.group===group&&n.ms).sort((a,b)=>a.ms-b.ms)[0]
}
function welcome(){
 return section('',line('focusURL','link','添加订阅')+line('manual','server','手动添加节点')+line('scan','scan','扫描二维码')+line('batch','download','从文件导入'))
}
function quickImport(){
 modal('添加订阅',input('firstURL','订阅链接','演示用，请勿输入真实凭据')+
 '<button class="accent" data-do="fillFirst">填入示例</button>',actions('preview','预览节点'))
}
const sampleSubscription=[['HK','香港 九龙 02','Trojan',27],['FR','法国 巴黎 01','VLESS',169]]
function previewImport(){
 const url=val('firstURL')
 if(!validURL(url)){
 toast('请输入完整的 HTTP 或 HTTPS 地址')
 return $('#firstURL').focus()
 }
 draft={protocol:'Subscribe',url}
 modal('预览订阅',sampleSubscription.map(([code,name,protocol])=>'<div class="line preview">'+flag(code)+'<span class="grow">'+name+'</span><small>'+protocol+'</small></div>').join(''),actions('confirmFirst','导入 2 个节点'))
}
function replacement(){
 modal('订阅地址已失效',input('newURL','新订阅地址','https://example.org/renew')+
 '<button class="accent" data-do="fillNew">填入示例地址</button>'+note('已保留原有节点。'),actions('checkNew','验证并更新'))
}
function checkNew(){
 if(!validURL(val('newURL')))return toast('请输入完整的 HTTP 或 HTTPS 地址')
 if(networkDown)return toast('网络离线，请联网后重试')
 if(!invalidSource)return
 updates[invalidSource]=stamp()
 invalidSource=null
 log('订阅更新成功，节点无变化')
 done('订阅已更新，节点无变化')
}
function testRule(){
 const value=demoId==='split'?'https://wiki.office.example/docs':'example.cn'
 modal('测试规则',input('domain','域名或网址','example.org',value)+'<div id="result" role="status">'+note('只在本地匹配域名，不访问网站。')+'</div>',btn('evaluate','测试','','primary'))
}
function evaluate(){
 const raw=val('domain')
 let host
 try{
 const url=new URL(/^https?:\/\//i.test(raw)?raw:'https://'+raw)
 host=url.hostname.toLowerCase().replace(/\.$/,'')
 if(url.username||url.password||!/^([a-z0-9-]+\.)+[a-z0-9-]+$/.test(host))throw Error()
 }catch{return toast('请输入域名或完整的 HTTP、HTTPS 网址')}
 const [match,target]=rules().find(([s])=>s==='其他域名'||(s.startsWith('.')?host.endsWith(s):host===s))
 const actual=direct()?'直连':mode===1||mode===3&&policies[scene]===1?'代理':target
 const mismatch=actual!==target
 $('#message').textContent=''
 $('#result').innerHTML='<div class="prediction"><strong>'+esc(host)+' → '+actual+'</strong>'+
 '<p>'+esc(configs[config])+' 命中「'+esc(match)+'」 → '+target+'</p><p>'+
 (mismatch?'全局路由「'+effectiveRoute()+'」覆盖了配置规则。':'全局路由「'+effectiveRoute()+'」与规则结果一致。')+
 '</p></div>'+note(online?'仅预测流量去向，不代表网站可访问。':'当前未连接，以上是启用后的预测。')
 $('.actions').innerHTML=btn('evaluate','重新测试')+(mismatch?btn('applyRules','改用配置并复测','','primary'):btn('close','完成','','primary'))
}
function flowAction(key,id,i){
 const n=nodes.find(v=>v.id===i)
 switch(key){
 case 'recover':return recoveryOptions()
 case 'pause':return pauseSession()
 case 'resume':sheet.close();return resumeSession()
 case 'stopResume':sheet.close();cancelResume();log('取消自动恢复');return render()
 case 'restoreNet':{
 sheet.close()
 networkDown=false
 const resume=resumeWanted
 cancelResume()
 log('网络已恢复')
 if(resume)return connect(current)
 return render()
 }
 case 'retryNode':
 sheet.close()
 if(!interrupted)return
 return connect(interrupted,true)
 case 'rescue':sheet.close();if(n&&interrupted)return connect(n);return
 case 'manual':run('add');draft.protocol='Shadowsocks';return render()
 case 'fillFirst':$('#firstURL').value='https://example.org/subscribe';$('#message').textContent='';return $('#firstURL').focus()
 case 'preview':return previewImport()
 case 'confirmFirst':return insert()
 case 'fix':return replacement()
 case 'fillNew':$('#newURL').value='https://example.org/renew';return $('#newURL').focus()
 case 'checkNew':return checkNew()
 case 'applyRules':changeRoute(0,scene);return evaluate()

 }
}
document.addEventListener('input',e=>{
 if(e.target.id==='domain'){
 $('#result').innerHTML=note('只在本地匹配域名，不访问网站。')
 $('#message').textContent=''
 $('.actions').innerHTML=btn('evaluate','测试','','primary')
 }
})

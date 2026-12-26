// Settings and secondary actions never call a networking API.
const prefNames={fast:'TCP 快速打开',udp:'UDP 转发',tail:'Tailscale',demand:'按需求连接',notify:'通知',location:'位置',clip:'剪贴板',lan:'绕过局域网',widget:'显示托盘速率'}
function refreshDialog(k){
 if(k==='lan')return run('tunnel')
 if(k==='roomy')return run('appearance')
 if(prefNames[k])return run('prefBox:'+k)
}
function addFile(name,size='示例规则'){
 configs.push(unique(name,configs))
 fileMeta.push(stamp()+'  ·  '+size)
 done('已添加配置，点击文件名启用')
}
function loadBatch(items){
 if(!Array.isArray(items)||!items.length||items.length>500||items.some(n=>!n||typeof n.name!=='string'||!n.name.trim()||!protocols.slice(1).includes(n.protocol)))return toast('需要 1–500 条带名称和受支持协议的节点')
 const group='本地节点'
 let count=0
 const names=new Map(nodes.filter(n=>n.group===group).map(n=>[n.name,n]))
 for(const item of items){
 let name=item.name.trim()
 if(names.has(name)){
 if(prefs.overwrite){names.get(name).protocol=item.protocol;count++;continue}
 if(!prefs.rename)continue
 name=unique(name,[...names.keys()])
 }
 const obj=node(['',name,item.protocol,68],group)
 nodes.push(obj);names.set(name,obj);count++
 }
 if(!count)return toast('所有节点均已存在，未覆盖')
 const selected=groups[pool]
 groups=[group,...groups.filter(g=>g!==group)]
 pool=groups.indexOf(selected)
 current??=nodes[0]
 closed.delete(group);showNodes();toast('已导入 '+count+' 条，跳过 '+(items.length-count)+' 条')
}
function extraAction(key,id,i){
 const cycleLabels={method:'延迟测试方法',retention:'日志自动删除',language:'语言',fileUpdate:'更新配置',geoUpdate:'更新 GeoLite2 数据库',update:'更新订阅'}
 if(cycleLabels[key])return choices(cycleLabels[key],key,options[key])
 switch(key){
 case 'connection':return modal('连接状态',[
 ['状态',statusText()],['路由',effectiveRoute()],['目标',direct()?'直连':esc(current?.name||'未选择')],['运行时长',online?'<time>'+time()+'</time>':'—'],['下载 / 上传',online?'2.48 MB/s · 128 KB/s':'—']
 ].map(([k,v])=>'<div class="line between">'+k+'<span>'+v+'</span></div>').join('')+(previousNode&&online&&!pending&&!direct()?line('pickDetail:'+previousNode.id,'history','切回上一节点','',esc(previousNode.name)):''),(current?btn('locate','定位当前节点'):'')+(online&&!pending?btn('pause','暂停 5 分钟'):'')+btn('close','完成','','primary'))
 case 'locate':
 sheet.close();resetFilter();closed.delete(current?.group);render()
 $('.select[aria-pressed="true"]')?.scrollIntoView({block:'center'});return
 case 'more':return modal('节点操作',line('locate','pin','定位当前节点')+line('onlyFav','star',favorites?'显示全部节点':'只看收藏')+line('foldAll','layers',closed.size?'展开所有分组':'折叠所有分组'))
 case 'onlyFav':sheet.close();return run('favorites')
 case 'foldAll':closed=closed.size?new Set():new Set(groups);resetFilter();return done()
 case 'reveal':$('#secret').type=$('#secret').type==='password'?'text':'password';return
 case 'scan':return modal('扫描'+(page===1?'配置':'节点')+'二维码','<div class="scan">'+icon('scan',52)+'</div>'+note('使用示例模拟识别，不读取屏幕或摄像头。'),actions('simulate','模拟识别'))
 case 'simulate':
 if(page===1){run('import');$('#url').value='https://example.org/demo.conf';return}
 if(subpage!=='add')run('add')
 sheet.close();draft.protocol='Subscribe';return run('example')
 case 'import':return modal('从 URL 下载配置',input('url','配置地址','https://example.org/rules.conf')+note('仅模拟下载，使用示例规则。'),actions('load','下载'))
 case 'load':{
 if(!validURL(val('url')))return toast('请输入完整的 HTTP 或 HTTPS 配置地址')
 return addFile(new URL(val('url')).pathname.split('/').pop()||'rules.conf')
 }
 case 'newConfig':return modal('添加配置',line('create','file','新建配置')+line('localFile','folder','从本地文件导入')+line('import','cloud','从 URL 下载'))
 case 'create':return modal('新建配置',input('filename','文件名','rules.conf')+note('新文件包含局域网域名直连与其余域名代理两条示例规则。'),actions('createFile'))
 case 'createFile':{
 let name=val('filename')
 if(!name||/[\\/]/.test(name))return toast('请输入有效的文件名')
 return addFile(name.endsWith('.conf')?name:name+'.conf')
 }
 case 'localFile':return modal('导入本地配置','<label>本地文件<input id="local" type="file" accept=".conf,.txt"></label>'+note('原型仅使用文件名和大小。'),actions('localLoad','导入'))
 case 'localLoad':{
 const f=$('#local').files[0]
 if(!f)return toast('请选择文件')
 return addFile(f.name,(f.size/1024).toFixed(1)+' KB')
 }
 case 'file':return modal('配置详情','<h3>'+esc(configs[i])+'</h3>'+note(fileMeta[i])+line('rules:'+i,'file','查看规则')+option('setDefault:'+i,'设为默认配置',i===defaultFile)+option('enable:'+i,'启用此配置',i===config),btn('close','完成','','primary'))
 case 'setDefault':defaultFile=i;return done()
 case 'enable':sheet.close();return run('config:'+i)
 case 'batch':return modal('导入节点','<label>节点清单<input id="batchFile" type="file" accept=".json"></label>'+
 note('读取本原型导出的 JSON 清单。节点将加入本地分组，同名时'+(prefs.overwrite?'更新协议':prefs.rename?'自动重命名':'跳过')+'。仅处理名称和协议。')+btn('sampleBatch','导入示例','file'),actions('loadBatch','导入'))
 case 'sampleBatch':return loadBatch([{name:'本地节点 01',protocol:'SOCKS5'},{name:'本地节点 02',protocol:'HTTP'}])
 case 'loadBatch':{
 const input=$('#batchFile'),f=input.files[0]
 if(!f||f.size>1024*1024)return toast('请选择不超过 1 MB 的 JSON 文件')
 return f.text().then(s=>{if(sheet.open&&input.isConnected)loadBatch(JSON.parse(s))}).catch(()=>toast('文件无法读取或格式错误'))
 }
 case 'transfer':return modal('局域网设备传输',note('模拟接收节点清单。'),actions('sampleBatch','模拟接收'))
 case 'grouping':case 'scenes':case 'stats':return navigate(key)
 case 'pool':pool=i;return render()
 case 'scene':return changeRoute(mode,i)
 case 'policy':return modal(sceneNames[scene],modes.slice(0,3).map((m,k)=>option('setPolicy:'+k,m,policies[scene]===k)).join(''))
 case 'setPolicy':{
 const prev=direct()
 policies[scene]=i;sheet.close()
 return changeRoute(mode,scene,prev)
 }
 case 'appearance':return modal('外观',
 '<div class="identity-options">'+Object.entries(identities).map(([k,name])=>
 '<button data-do="identity:'+k+'" aria-pressed="'+(prefs.identity===k)+'"><img alt="" src="assets/'+(k==='a'?'':k+'/')+'app.svg"><span>'+k.toUpperCase()+' · '+name+'</span></button>').join('')+'</div>'+
 option('setTheme:dark','深色',prefs.theme==='dark')+option('setTheme:light','浅色',prefs.theme==='light')+toggle('roomy','','宽松行距'),
 '<a href="design/compare.html">对比三套方案 ↗</a>'+btn('close','完成','','primary'))
 case 'identity':prefs.identity=id;save();render();return run('appearance')
 case 'setTheme':prefs.theme=id;save();render();return run('appearance')
 case 'prefBox':return modal(prefNames[id],toggle(id,'',prefNames[id])+note('演示偏好仅保存在当前浏览器，不改变系统设置或权限。'),btn('close','完成','','primary'))
 case 'widget':return run('prefBox:widget')
 case 'tunnel':return modal('隧道',toggle('lan','home','绕过局域网')+note('仅预览隧道设置，未接管系统流量。'),btn('close','完成','','primary'))
 case 'proxy':return modal('代理',line('route','compass','全局路由',modes[mode])+note('选中节点　'+esc(current?.name||'无')))
 case 'diagnosis':return modal('诊断',note('根据当前演示状态检查，不发起网络请求。')+[
 ['选中节点',current?esc(current.name):'未选择'],['连通性',current?delay(current):'未测'],['路由',effectiveRoute()],['启用配置',esc(configs[config])]
 ].map(([k,v])=>'<div class="line between">'+k+'<span>'+v+'</span></div>').join(''),btn('close','完成','','primary'))
 case 'about':return modal('关于 nuclearboat','<img class="lockup" src="'+lockup()+'" alt="nuclearboat">'+note('桌面交互原型 4.0。连接、测速、流量和远端导入均为模拟。仅偏好设置保存在浏览器中。')+'<div class="links"><a href="design/product.html">功能定义</a><a href="design/index.html">视觉规范</a><a href="design/reference.html">原型分析</a></div>')
 default:return flowAction(key,id,i)
 }
}

// Independent entry states for the desktop prototype.
const demoId=new URLSearchParams(location.search).get('scenario')
const exercise=['first','slow','pause','travel','drop','offline','expired','split'].includes(demoId)
function setupDemo(){
 if(!exercise)return
 logs=[]
 switch(demoId){
 case 'first':groups=[];nodes=[];online=false;current=null;break
 case 'slow':current.ms=318;break
 case 'travel':mode=3;break
 case 'drop':current.ms=null;online=false;interrupted=current;log('当前节点超时，连接中断');break
 case 'offline':online=false;networkDown=true;resumeWanted=true;log('网络离线，等待恢复');break
 case 'expired':invalidSource=initialGroup;log('订阅地址已失效，保留上次更新结果');break
 case 'split':mode=1;config=1;page=1;break
 }
 if(online)log('正在使用 '+current.name+' · '+configs[config])
}

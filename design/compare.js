const variants=Array.from(document.querySelectorAll('.variant'))
const dialog=document.querySelector('#zoom')
let theme='dark',index=0
function show(next){
 index=(next+variants.length)%variants.length
 document.querySelector('#detail').src=variants[index].querySelector('.screen img').src
 document.querySelectorAll('[data-zoom]').forEach((b,i)=>b.setAttribute('aria-pressed',i===index))
 if(!dialog.open)dialog.showModal()
}
function setTheme(next){
 theme=next
 document.querySelectorAll('[data-mode]').forEach(b=>b.setAttribute('aria-pressed',b.dataset.mode===theme))
 variants.forEach(v=>{
 const key=v.dataset.key
 v.querySelector('.screen img').src='../previews/'+(theme==='dark'?'home':'light')+(key==='a'?'':'-'+key)+'.png'
 v.querySelector('.demo').href='../index.html?vi='+key+'&theme='+theme
 })
 document.querySelector('.swap').textContent='切换到'+(theme==='dark'?'浅色':'深色')
 if(dialog.open)show(index)
}
variants.forEach((v,i)=>v.querySelector('.screen').onclick=()=>show(i))
document.querySelectorAll('[data-zoom]').forEach((b,i)=>b.onclick=()=>show(i))
document.querySelectorAll('[data-mode]').forEach(b=>b.onclick=()=>setTheme(b.dataset.mode))
document.querySelector('.dismiss').onclick=()=>dialog.close()
document.querySelector('.swap').onclick=()=>setTheme(theme==='dark'?'light':'dark')
document.addEventListener('keydown',e=>{
 if(!dialog.open)return
 if(e.key==='ArrowLeft')show(index-1)
 if(e.key==='ArrowRight')show(index+1)
})

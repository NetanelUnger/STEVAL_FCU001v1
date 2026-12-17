'use strict';
const MotorWiki=(()=>{
  const root=document.getElementById('fcu-motor-wiring');
  const area=root.querySelector('.layout'),svg=area.querySelector('svg');
  const buttons=[...root.querySelectorAll('button')];
  const specs={
    1:{pin:'P1',cw:true,right:true,front:false,corner:'אחורי ימני'},
    2:{pin:'P4',cw:false,right:true,front:true,corner:'קדמי ימני'},
    3:{pin:'P2',cw:true,right:false,front:true,corner:'קדמי שמאלי'},
    4:{pin:'P5',cw:false,right:false,front:false,corner:'אחורי שמאלי'}
  };
  let pick=1,prevW=0;
  const fg='var(--foreground)',bg='var(--background)',ed='var(--ed)',rule='var(--rule)',tint='var(--tint)';
  const ink=m=>specs[m].cw?'var(--cw)':'var(--cc)';
  function add(kind,props,text){
    const el=document.createElementNS('http://www.w3.org/2000/svg',kind);
    for(const [k,v] of Object.entries(props))el.setAttribute(k,v);
    if(text!=null)el.textContent=text;
    svg.append(el);return el;
  }
  const rect=(x,y,w,h,r,fill,stroke,width=1)=>add('rect',{x,y,width:w,height:h,rx:r,fill,stroke,'stroke-width':width});
  const circle=(cx,cy,r,fill,stroke='none',width=1)=>add('circle',{cx,cy,r,fill,stroke,'stroke-width':width});
  const path=(d,stroke,width=1)=>add('path',{d,stroke,fill:'none','stroke-width':width,'stroke-linecap':'round','stroke-linejoin':'round'});
  const label=(x,y,t,size=13,color=fg,weight=500)=>add('text',{x,y,fill:color,'font-size':size,'font-weight':weight,'text-anchor':'middle','dominant-baseline':'central'},t);
  function draw(){
    const w=Math.floor(area.getBoundingClientRect().width);
    if(w<100)return;
    prevW=w;
    const compact=w<520,c=w/2,bw=compact?Math.min(270,w-38):Math.min(292,w*.49);
    const x=c-bw/2,h=bw*.86,top=compact?135:62,bottom=top+h;
    const r=compact?28:34,bH=Math.max(...buttons.map(b=>b.offsetHeight),34);
    const high=compact?41:67,low=compact?bottom+42:bottom-52;
    const total=Math.ceil(Math.max(bottom+14,low+r+18+bH));
    const margin=compact?Math.round(w*.215):Math.round(x*.49);
    const dy=compact?6:10;
    svg.replaceChildren();svg.setAttribute('viewBox','0 0 '+w+' '+total);
    svg.style.height=total+'px';
    const side=m=>specs[m].right?w-margin:margin;
    const level=m=>specs[m].front?high:low;
    const cell=(bw-10)/5;
    const port=i=>x+5+cell*(i+.5);
    const order=[4,2,3,1,0];
    for(const b of buttons){
      const m=Number(b.dataset.m),s=specs[m],xx=side(m),yy=level(m),dir=s.right?-1:1;
      const arm='M'+xx+' '+yy+' L'+(c-dir*bw*.15)+' '+(top+h*(s.front?.35:.74));
      path(arm,rule,15);path(arm,tint,12);
      b.parentElement.style.left=xx+'px';b.parentElement.style.top=(yy+r+dy)+'px';
      b.setAttribute('aria-pressed',String(pick===m));
    }
    path('M'+c+' 28 v-20 m-6 7 l6 -7 l6 7',fg,1.8);
    label(c,42,'קדימה',14);
    rect(x,top+2,bw,h,7,tint,ed);
    rect(x,top,bw,h,7,'var(--plate)',ed);
    for(const [i,m] of order.entries()){
      const cx=port(i),col=m?ink(m):fg,on=m===pick;
      if(on)add('path',{d:'M'+(cx-6)+' '+(top-9)+'h12l-6 7Z',fill:col});
      rect(cx-cell/2+2,top+6,cell-4,58,4,on?'color-mix(in srgb,'+col+' 14%,var(--background))':bg,on?col:rule,on?2:1);
      label(cx,top+16,m?specs[m].pin:'BT1',12,fg,on?700:500);
      for(const sign of [-1,1]){
        const tx=cx+sign*cell*.192,positive=(m!==0)===(sign===1);
        circle(tx,top+34,7,positive?'var(--hot)':fg);
        path('M'+(tx-3.4)+' '+(top+34)+'h6.8',bg,1.65);
        if(positive)path('M'+tx+' '+(top+30.6)+'v6.8',bg,1.65);
      }
      label(cx,top+53,m?'M'+m:'סוללה',12,m?'color-mix(in srgb,'+col+' 65%,var(--foreground))':fg,650);
      if(m)rect(cx-cell/2+2,top+6,cell-4,58,4,'transparent','none').dataset.pick=m;
    }
    const chipX=c-15,chipY=top+h*.548;
    for(let k=-3;k<=3;k++){
      path('M'+(chipX-29)+' '+(chipY+k*5)+'h58 M'+(chipX+k*5)+' '+(chipY-29)+'v58',ed,2.2);
    }
    rect(chipX-22,chipY-22,44,44,3,tint,ed);
    circle(chipX-15,chipY-15,2,ed);
    label(chipX,chipY+2,'F401',11);
    for(let j=0;j<5;j++){
      rect(x+10,top+75+j*11,14,6,1,bg,rule);
      rect(x+30,top+75+j*11,6,6,1,tint,rule);
    }
    const usb=top+83;
    rect(x+bw-27,usb-14,32,28,2,bg,ed);
    rect(x+bw,usb-10,6,20,1,tint,ed);
    label(x+bw-46,usb,'USB',12);
    rect(x+bw-31,top+h*.51,28,41,2,bg,ed);
    for(let j=0;j<5;j++)for(let k=0;k<2;k++)circle(x+bw-22+10*k,top+h*.51+6+j*7,2,ed);
    rect(x+17,bottom-49,bw*.35,38,3,bg,ed);
    rect(x+24,bottom-43,bw*.35-14,21,2,tint,rule);
    label(x+17+bw*.175,bottom-32,'BLE',11);
    path('M'+(c+42)+' '+(bottom-50)+'v-27m-5 6l5 -6l5 6',ed,1.8);
    label(c+bw*.195,bottom-23,'FCU001V1',12);
    for(const m of [3,2,4,1]){
      const a=side(m),b=level(m),f=specs[m].cw?1:-1,col=ink(m);
      circle(a,b,r+4,bg,m===pick?col:rule,m===pick?1.8:1);
      circle(a,b,r-8,tint,rule);
      const rad=r-2;
      path('M'+(a+f*rad)+' '+b+' A'+rad+' '+rad+' 0 1 '+(f===1?1:0)+' '+a+' '+(b-rad),col,2.4);
      path('M'+(a-f*6)+' '+(b-rad-4)+'l'+f*6+' 4l'+(-f*6)+' 4',col,2.4);
      label(a,b,specs[m].cw?'CW':'CCW',12,fg,650);
      if(m===pick){
        const dot=circle(a,b+rad,4.7,col,bg,1.4);
        dot.setAttribute('class',f===1?'trace-dot':'trace-dot reverse');
        dot.style.transformOrigin=a+'px '+b+'px';
      }
      circle(a,b,r+4,'transparent').dataset.pick=m;
    }
    document.getElementById('wikiTestMotor').textContent='M'+pick;
    root.querySelector('.picked').textContent='M'+pick+' · '+specs[pick].pin;
    root.querySelector('.corner').textContent=specs[pick].corner;
    root.querySelector('.sense').textContent=specs[pick].cw?'עם כיוון השעון ↻':'נגד כיוון השעון ↺';
  }
  function select(m){
    if(!Object.hasOwn(specs,m))return;
    pick=Number(m);draw();
  }
  for(const b of buttons)b.addEventListener('click',()=>select(b.dataset.m));
  svg.addEventListener('click',event=>select(event.target.dataset.pick));
  draw();
  new ResizeObserver(entries=>{
    if(Math.floor(entries[0].contentRect.width)!==prevW)requestAnimationFrame(draw);
  }).observe(area);
  return {select,selected:()=>pick};
})();


const fs = require('fs');
function readBmp(p){const b=fs.readFileSync(p);const off=b.readInt32LE(10),w=b.readInt32LE(18),h=Math.abs(b.readInt32LE(22));const bpp=b.readInt16LE(28);const per=bpp/8;const stride=Math.floor((w*per+3)/4)*4;return {b,off,w,h,per,stride};}
function px(im,x,y){const o=im.off+(im.h-1-y)*im.stride+x*im.per;return [im.b[o+2],im.b[o+1],im.b[o]];}
const a=readBmp(process.argv[2]), c=readBmp(process.argv[3]);
let se=0,n=0,sd=[0,0,0],satA=0,satC=0;
for(let y=0;y<a.h;y+=2)for(let x=0;x<a.w;x+=2){
  const p=px(a,x,y),q=px(c,x,y);
  for(let k=0;k<3;k++){const d=p[k]-q[k];se+=d*d;sd[k]+=d;}
  satA+=Math.max(...p)-Math.min(...p); satC+=Math.max(...q)-Math.min(...q);
  n++;
}
const mse=se/(n*3); const psnr=mse>0?10*Math.log10(255*255/mse):99;
console.log(JSON.stringify({psnr:+psnr.toFixed(2),meanDelta:sd.map(v=>+(v/n).toFixed(2)),satA:+(satA/n).toFixed(1),satC:+(satC/n).toFixed(1),pixels:n}));

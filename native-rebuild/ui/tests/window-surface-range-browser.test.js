import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {writeFile} from 'node:fs/promises';
import {homedir} from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness} from './component-settings-browser.mjs';

function nativeFixture({theme}) {
  const listeners=new Set();
  const emit=data=>listeners.forEach(listener=>listener({data}));
  const settings={version:1,type:'app-settings-state',revision:1,language:'zh-CN',uiTheme:theme,
    interfaceScale:68,performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'},autostart:false,busy:false,error:'',
    update:{status:'idle',version:'',progress:0}};
  const dock={version:1,type:'dock-state',enabled:true,running:true,material:'liquid-glass',
    reflection:true,reflectionRatio:100,reflectionTransparency:42,systemTray:false,
    iconScale:95,position:50,positionMode:'left',positionOffset:0,bottomOffset:0,iconSpacing:16,
    pinned:2,added:0,materialStatus:'native-ready',loadStatus:'loaded',error:'',result:'snapshot',saved:false};
  window.surfaceFixture={emit};
  window.chrome={webview:{addEventListener:(_,fn)=>listeners.add(fn),removeEventListener:(_,fn)=>listeners.delete(fn),
    postMessage(command) {
      if(command==='v1|ready')queueMicrotask(()=>{
        emit(settings);emit(dock);
        emit({version:1,type:'wallpaper-state',revision:1,status:'idle',error:'',loadStatus:'fresh',
          playerAvailable:true,catalogStatus:'ready',catalogError:'',likedIds:[],catalog:[],library:[],displays:[],
          download:{id:'',status:'idle',received:0,total:0,error:''},pauseFullscreen:false});
      });
      if(command?.scope==='app-settings'&&command.action==='snapshot')queueMicrotask(()=>emit(settings));
    }}};
}

test('production pages preserve transparent corners and native slider fill at every value',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:90000,
},async t=>{
  const output=process.env.LUME_SURFACE_BROWSER_OUTPUT||fileURLToPath(new URL('../../../build-artifacts/ui-surface-range-20261127/',import.meta.url));
  const ui=process.env.LUME_UI_PAYLOAD_ROOT||fileURLToPath(new URL('../',import.meta.url));
  const harness=await createBrowserHarness(output,path.resolve(ui));
  const dependency=process.env.LUME_PLAYWRIGHT_DIR||path.join(homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node/node_modules/playwright');
  const {PNG}=createRequire(path.join(dependency,'package.json'))('pngjs');
  const samples=[];
  try {
    for(const theme of ['dark-violet','light-blue']) {
      const page=await harness.browser.newPage({viewport:{width:1536,height:864},reducedMotion:'no-preference'});
      const errors=[];page.on('pageerror',error=>errors.push(error.message));
      await page.addInitScript(nativeFixture,{theme});await page.goto(harness.origin);
      assert.equal(await page.evaluate(()=>document.documentElement.dataset.uiTheme),'dark-violet');
      await page.evaluate(()=>document.fonts.ready);
      for(const route of ['home','wallpaperLocal','desktopBeauty','applicationSettings','dock','dynamicIsland']) {
        if(route!=='home')await page.evaluate(route=>surfaceFixture.emit({version:1,type:'navigate',page:route,
          ...(route==='applicationSettings'?{section:'general'}:{})}),route);
        await page.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))));
        // Pixel alpha proves the desktop can show through; CSS radius alone cannot.
        const buffer=await page.screenshot({omitBackground:true});
        const png=PNG.sync.read(buffer);
        const alpha=(x,y)=>png.data[(y*png.width+x)*4+3];
        const corners=[[0,0],[png.width-1,0],[0,png.height-1],[png.width-1,png.height-1]];
        for(const [x,y] of corners)assert.equal(alpha(x,y),0,`${theme}/${route}: corner must be transparent`);
        assert.equal(alpha(40,40),255,`${theme}/${route}: interior stays opaque`);
        const edgeAlpha=[];for(let x=0;x<35;x++)edgeAlpha.push(alpha(x,10));
        assert.ok(edgeAlpha.some(value=>value>0&&value<255),`${theme}/${route}: antialiased edge retained`);
        const entry={theme,route,corners:corners.map(([x,y])=>alpha(x,y)),edgeAlpha};samples.push(entry);
        if(['applicationSettings','dock','home'].includes(route)) {
          await writeFile(path.join(output,`${theme}-${route}-alpha.png`),buffer);
          // A fixed blue backdrop makes the actual transparent corners inspectable.
          for(let i=0;i<png.data.length;i+=4){const a=png.data[i+3]/255;
            for(let c=0;c<3;c++)png.data[i+c]=Math.round(png.data[i+c]*a+[68,116,160][c]*(1-a));png.data[i+3]=255;}
          await writeFile(path.join(output,`${theme}-${route}.png`),PNG.sync.write(png));
        }
        if(route==='applicationSettings') {
          const range=page.locator('#application-interface-scale');
          assert.equal(await range.inputValue(),'68');
          assert.equal(await range.evaluate(el=>getComputedStyle(el,'::-webkit-slider-runnable-track').getPropertyValue('--range-progress').trim()),'72%');
          const image=PNG.sync.read(buffer),r=await range.boundingBox(),y=Math.round(r.y+r.height/2);
          const blue=x=>{const i=(y*image.width+Math.round(x))*4;return image.data[i+2]>image.data[i]+30;};
          assert.ok(blue(r.x+r.width*.62),'68% on the 50..75 range must fill beyond the midpoint');
          assert.equal(blue(r.x+r.width*.86),false,'unfilled track must remain beyond the thumb');
        }
        if(['applicationSettings','dock'].includes(route)) {
          const selector=route==='dock'?'#dock-icon-scale':'#application-interface-scale';
          const r=await page.locator(selector).boundingBox(),x=Math.round(r.x+r.width*.9),y=Math.round(r.y+r.height/2);
          const image=PNG.sync.read(buffer),offset=(y*image.width+x)*4;
          const rgb=[...image.data.subarray(offset,offset+3)],expected=[72,72,78];
          assert.ok(rgb.every((value,index)=>Math.abs(value-expected[index])<=3),
            `${theme}/${route}: the unfilled track must be solid gray rather than the page surface; got ${rgb}`);
          entry.unfilledTrack=rgb;
        }
        const values=await page.locator('.setting-range input[type="range"]:not([data-island-hover-delay])').evaluateAll(elements=>{
          const results=[];
          for(const element of elements) {
            const min=Number(element.min),max=Number(element.max),previous=element.value;
            const previousProgress=element.style.getPropertyValue('--range-progress');
            for(const percent of [0,25,72,100]) {
              element.value=String(min+(max-min)*percent/100);element.style.setProperty('--range-progress',percent+'%');
              const track=getComputedStyle(element,'::-webkit-slider-runnable-track');
              results.push({id:element.id,percent,trackProgress:track.getPropertyValue('--range-progress').trim(),gradient:track.backgroundImage});
            }
            element.value=previous;element.style.setProperty('--range-progress',previousProgress);
          }return results;
        });
        for(const result of values)assert.equal(result.trackProgress,result.percent+'%',`${result.id}: track inherits input progress`);
        entry.ranges=values;
      }
      assert.deepEqual(errors,[]);await page.close();
    }
    assert.ok(samples.some(sample=>sample.ranges.length>10));
    await writeFile(path.join(output,'surface-range-check.json'),JSON.stringify({uiRoot:ui,samples},null,2));
    t.diagnostic(`Pixel screenshots and range measurements: ${output}`);
  }finally{await harness.close();}
});

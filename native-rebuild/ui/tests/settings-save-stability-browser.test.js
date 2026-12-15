import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {readFile,writeFile} from 'node:fs/promises';
import {createBrowserHarness} from './component-settings-browser.mjs';

function installHost() {
  const listeners=new Set();
  const dock={version:1,type:'dock-state',enabled:true,running:true,material:'liquid-glass',reflection:false,
    systemTray:false,iconScale:100,position:50,positionMode:'center',positionOffset:0,bottomOffset:0,iconSpacing:10,
    pinned:11,added:0,launchpadScale:100,launchpadIconScale:100,materialStatus:'native-ready',loadStatus:'loaded',error:'',result:'snapshot',saved:false};
  const calendar={enabled:true,running:true,locked:false,theme:'spacious',material:'frosted-glass',textColor:'#ffffff',highlightColor:'#0a84ff'};
  const emit=data=>listeners.forEach(listener=>listener({data}));
  const calendarMessage=(extra={})=>({version:1,type:'calendar-settings',calendar:{...calendar},materialStatus:'native-ready',
    loadStatus:'loaded',result:'snapshot',saved:false,error:'',...extra});
  window.stabilityFixture={writes:[],acks:[],failNext:false,
    navigate:page=>emit({version:1,type:'navigate',page}),
    heartbeat:()=>emit({version:1,type:'diagnostics-state',schemaVersion:1,revision:1,available:true,storage:'ready',events:[],health:{},mismatches:[]})};
  window.chrome={webview:{addEventListener:(_,listener)=>listeners.add(listener),removeEventListener:(_,listener)=>listeners.delete(listener),
    postMessage(command) {
      if(command==='v1|ready')queueMicrotask(()=>{
        emit({version:1,type:'app-settings-state',revision:1,language:'zh-CN',uiTheme:'light-blue',performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'},
          autostart:false,busy:false,error:'',update:{status:'idle',version:'',progress:0}});
        emit({...dock});emit(calendarMessage());emit({version:1,type:'navigate',page:'dock'});
      });
      if(typeof command!=='string')return;
      const match=/^v1\|(dock|calendar)\|(enabled|reflection|material|iconScale|theme)\|(.+)$/.exec(command);
      if(!match)return;
      const [,scope,key,raw]=match,fail=window.stabilityFixture.failNext;
      window.stabilityFixture.failNext=false;window.stabilityFixture.writes.push(command);
      setTimeout(()=>{
        if(!fail)(scope==='dock'?dock:calendar)[key]=['reflection','enabled'].includes(key)?raw==='true':key==='iconScale'?Number(raw):raw;
        dock.running=dock.enabled;
        const extra={result:'applied',saved:!fail,error:fail?'save':''};
        emit(scope==='dock'?{...dock,...extra}:calendarMessage(extra));
        window.stabilityFixture.acks.push({scope,key,value:raw,fail});
      },180);
    }}};
}

async function operation(page,report,{name,scope,source,kind='button',value,watch,duplicate,focus,screenshot}) {
  const result=await page.evaluate(async({scope,source,kind,value,watch,duplicate,focus})=>{
    const panel=document.querySelector(`[data-settings-scope="${scope}"]`),body=panel.querySelector('.settings-body'),control=document.querySelector(source);
    const focused=document.querySelector(focus||source);focused.focus({preventScroll:true});
    const sample=()=>({sameRoot:panel===document.querySelector(`[data-settings-scope="${scope}"]`),scroll:body.scrollTop,
      focus:document.activeElement===focused,
      controls:watch.map(selector=>{const el=document.querySelector(selector),style=getComputedStyle(el),r=el.getBoundingClientRect();
        return {selector,opacity:Number(style.opacity),visible:style.visibility!=='hidden'&&style.display!=='none'&&r.width>0&&r.height>0};})});
    const before=sample(),startCount=stabilityFixture.writes.length,start=performance.now();
    if(kind==='range'){control.value=String(value);control.dispatchEvent(new Event('input',{bubbles:true}));control.dispatchEvent(new Event('change',{bubbles:true}));}
    else control.click();
    const pending=watch.map(selector=>{const el=document.querySelector(selector);return {selector,disabled:el.disabled,ariaDisabled:el.getAttribute('aria-disabled')};});
    // Synthetic repeat input still goes through the real delegated controller.
    const repeat=document.querySelector(duplicate||source);
    repeat.dispatchEvent(new MouseEvent('click',{bubbles:true}));
    if(kind==='range')control.dispatchEvent(new Event('change',{bubbles:true}));
    const samples=[sample()];
    while(performance.now()-start<125){await new Promise(requestAnimationFrame);samples.push(sample());}
    return {before,pending,samples,writes:stabilityFixture.writes.length-startCount};
  },{scope,source,kind,value,watch,duplicate,focus});
  report.push({name,...result});
  if(screenshot)await page.screenshot({path:screenshot});
  assert.equal(result.writes,1,name+': pending lock rejects duplicate native writes');
  assert.ok(result.pending.some(control=>control.disabled||control.ariaDisabled==='true'),name+': pending controls remain locked');
  for(const sample of result.samples) {
    assert.equal(sample.sameRoot,true,name+': save does not replace the settings root');
    assert.equal(sample.scroll,result.before.scroll,name+': save preserves scroll');
    assert.equal(sample.focus,true,name+': save preserves the active control');
    sample.controls.forEach((control,index)=>{
      assert.equal(control.visible,result.before.controls[index].visible,name+': unrelated controls stay visible');
      assert.ok(Math.abs(control.opacity-result.before.controls[index].opacity)<.01,
        `${name}: ${control.selector} opacity stays ${result.before.controls[index].opacity}, observed ${control.opacity}`);
    });
  }
  await page.waitForFunction(count=>stabilityFixture.acks.length===count,await page.evaluate(()=>stabilityFixture.writes.length));
}

test('saving settings keeps the page, unrelated controls, focus and scroll steady until native acknowledgement',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:45000,
},async()=>{
  const baseline=process.env.LUME_UI_PAYLOAD_ROOT||process.env.LUME_STABILITY_UI_ROOT;
  const output=process.env.LUME_STABILITY_BROWSER_OUTPUT||fileURLToPath(new URL('../../../build-artifacts/settings-save-stability-20261127'+(baseline?'-baseline':'')+'/',import.meta.url));
  const harness=await createBrowserHarness(output),report=[];
  const page=await harness.browser.newPage({viewport:{width:1536,height:1000},reducedMotion:'no-preference'}),errors=[];
  page.on('pageerror',error=>errors.push(error.message));
  try {
    if(baseline)await page.route(harness.origin+'/**',async route=>{
      const pathname=new URL(route.request().url()).pathname,target=path.resolve(baseline,'.'+(pathname==='/'?'/index.html':pathname));
      if(!target.startsWith(path.resolve(baseline)+path.sep))return route.abort();
      try {await route.fulfill({body:await readFile(target),contentType:({'.html':'text/html','.js':'text/javascript','.css':'text/css','.svg':'image/svg+xml','.png':'image/png','.webp':'image/webp'})[path.extname(target)]||'application/octet-stream'});}
      catch {await route.fulfill({status:404,body:''});}
    });
    await page.addInitScript(installHost);await page.goto(harness.origin);await page.locator('#dock-icon-scale').waitFor();
    await operation(page,report,{name:'dock-reflection',scope:'dock',source:'[data-action="dock-reflection"]',watch:['#dock-icon-scale','#dock-bottom-offset'],
      screenshot:path.join(output,'ink-night-dock-saving.png')});
    assert.equal(await page.locator('[data-action="dock-reflection"]').getAttribute('aria-checked'),'true');
    await operation(page,report,{name:'dock-size',scope:'dock',source:'#dock-icon-scale-number',kind:'range',value:105,
      watch:['#dock-bottom-offset','[data-action="dock-reflection"]']});
    assert.equal(await page.locator('#dock-icon-scale').inputValue(),'105');
    await page.evaluate(()=>stabilityFixture.failNext=true);
    await operation(page,report,{name:'dock-size-failure',scope:'dock',source:'#dock-icon-scale-number',kind:'range',value:117,
      watch:['#dock-bottom-offset','[data-action="dock-reflection"]']});
    assert.equal(await page.locator('#dock-icon-scale-number').inputValue(),'105','failed save restores the confirmed value');
    await page.locator('[data-tab="settings"]').click();
    await operation(page,report,{name:'dock-material',scope:'dock',source:'[data-dock-material="frosted-glass"]',
      watch:['#dock-launchpad-scale','[data-action="dock-show-running"]']});
    assert.equal(await page.locator('[data-dock-material="frosted-glass"]').getAttribute('aria-pressed'),'true');
    await page.evaluate(()=>{window.settingsRootBeforeHeartbeat=document.querySelector('[data-settings-scope="dock"]');stabilityFixture.heartbeat();});
    await page.waitForTimeout(60);
    assert.equal(await page.evaluate(()=>settingsRootBeforeHeartbeat===document.querySelector('[data-settings-scope="dock"]')),true,
      'non-rendered diagnostics state cannot reconstruct a settings page');
    await page.evaluate(()=>stabilityFixture.navigate('calendar'));
    await page.locator('#calendar-theme').click();
    await operation(page,report,{name:'calendar-theme',scope:'calendar',source:'[data-select-owner="calendar-theme"][data-select-value="split"]',
      focus:'#calendar-theme',watch:['#calendar-material','[data-action="calendar-textColor"]'],duplicate:'#calendar-material'});
    assert.match(await page.locator('#calendar-theme').textContent(),/样式二/);
    await page.screenshot({path:path.join(output,'ink-night-calendar-after-save.png')});
    await page.evaluate(()=>stabilityFixture.navigate('dock'));
    await page.locator('[data-settings-scope="dock"] [data-action="back"]').click();
    await page.locator('[data-action="dock-toggle"]').click();
    await page.locator('#notice').waitFor({state:'visible'});
    assert.match(await page.locator('#notice').textContent(),/Dock 设置已应用并保存/);
    const feedback=await page.locator('#notice').evaluate(el=>{
      const style=getComputedStyle(el);return {color:style.color,background:style.backgroundColor};
    });
    assert.equal(feedback.color,'rgba(255, 255, 255, 0.85)');
    assert.equal(feedback.background,'rgba(20, 24, 30, 0.92)');
    report.push({name:'ink-night-save-notice',...feedback});
    await page.screenshot({path:path.join(output,'ink-night-save-notice.png')});
    assert.deepEqual(errors,[]);
  } finally {
    await writeFile(path.join(output,'save-stability.json'),JSON.stringify({baseline:baseline||null,report,errors},null,2));
    await page.close();await harness.close();
  }
});

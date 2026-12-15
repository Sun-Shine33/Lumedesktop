import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {writeFile} from 'node:fs/promises';
import {createBrowserHarness} from './component-settings-browser.mjs';
import {defaultIslandNotificationPreferences} from '../island-notifications-protocol.js';

function installHost({defaults,theme}) {
  const listeners=new Set(),commands=[];
  let settings={version:1,type:'app-settings-state',revision:1,language:'zh-CN',uiTheme:theme,interfaceScale:68,
    performanceSettings:{fullscreenBehavior:'ignore',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'},autostart:false,busy:false,error:'',update:{status:'idle',version:'',progress:0}};
  let dock={version:1,type:'dock-state',enabled:false,running:false,material:'liquid-glass',reflection:false,
    systemTray:false,iconScale:95,position:50,positionMode:'center',positionOffset:0,bottomOffset:0,iconSpacing:16,
    pinned:0,added:0,launchpadScale:100,launchpadIconScale:100,materialStatus:'inactive',loadStatus:'loaded',error:'',result:'snapshot',saved:false};
  let island={version:1,type:'dynamicIsland-state',enabled:false,running:false,locked:true,expanded:false,
    focusing:false,finished:false,remaining:0,hideFullscreen:true,topmost:false,hover:false,autoHide:false,
    size:'standard',material:'none',shape:'capsule',leftWidget:0,rightWidget:0,screen:1,screens:[1],
    loadStatus:'loaded',error:'',result:'snapshot',saved:false};
  let notifications={version:1,type:'island-notifications-state',preferences:defaults,revision:1,loaded:'loaded',
    result:'snapshot',saved:false,error:'',availability:'not-connected',receiving:false,
    runtime:{islandEnabled:false,care:'off',weather:'off',qq:'disabled',wechat:'disabled',qqRealtime:false}};
  const emit=data=>listeners.forEach(listener=>listener({data}));
  window.motionRegression={commands,navigate:page=>emit({version:1,type:'navigate',page,...(page==='applicationSettings'?{section:'general'}:{})})};
  window.chrome={webview:{addEventListener:(_,listener)=>listeners.add(listener),removeEventListener:(_,listener)=>listeners.delete(listener),
    postMessage(command) {
      commands.push(command);
      if(command==='v1|ready')queueMicrotask(()=>{
        [settings,dock,island,notifications,{version:1,type:'wallpaper-state',revision:1,status:'idle',error:'',loadStatus:'fresh',
          playerAvailable:true,catalogStatus:'ready',catalogError:'',likedIds:[],catalog:[],library:[],displays:[],
          download:{id:'',status:'idle',received:0,total:0,error:''},pauseFullscreen:false}].forEach(emit);
      });
      if(typeof command==='string'&&command.startsWith('v1|dock|'))setTimeout(()=>{
        const [,,key,raw]=command.split('|');dock={...dock,[key]:raw==='true',result:'applied',saved:true};
        if(key==='enabled')dock.running=dock.enabled;emit(dock);
      },35);
      if(typeof command==='string'&&command.startsWith('v1|dynamicIsland|')&&!command.includes('|preview|'))setTimeout(()=>{
        const [,,key,raw]=command.split('|');island={...island,[key]:raw==='true',result:'applied',saved:true};emit(island);
      },35);
      if(command?.scope==='app-settings')setTimeout(()=>{
        if(command.action==='performanceSettings')settings={...settings,performanceSettings:command.value,revision:settings.revision+1};
        else if(command.action!=='snapshot')settings={...settings,[command.action]:command.value,revision:settings.revision+1};emit(settings);
      },35);
      if(command?.scope==='island-notifications')setTimeout(()=>{
        if(command.action==='set')notifications={...notifications,preferences:{...notifications.preferences,[command.key]:command.value},
          revision:notifications.revision+1,result:'applied',saved:true};emit(notifications);
      },35);
    }}};
}

async function sampleSwitch(page,selector,name,output) {
  const control=page.locator(selector);
  await control.evaluate(control=>{
    const target=control.matches('input')?control:control.querySelector('span');
    const position=()=>{
      const style=getComputedStyle(target,control===target?'::after':null);
      return control===target?control.getBoundingClientRect().x+parseFloat(style.marginLeft)+(style.transform==='none'?0:new DOMMatrixReadOnly(style.transform).m41):target.getBoundingClientRect().x;
    };
    const before=position();let frame=0;
    window.switchSample=new Promise((resolve,reject)=>{
      const check=()=>{
        const animation=target.getAnimations({subtree:true}).find(a=>['left','transform'].includes(a.transitionProperty));
        if(!animation){if(++frame>120)return reject(Error('No thumb slide on '+control.outerHTML));requestAnimationFrame(check);return;}
        animation.pause();const duration=Number(animation.effect.getTiming().duration),samples=[];
        for(const fraction of [0,.25,.6,1]){animation.currentTime=duration*fraction;samples.push({fraction,x:position()});}
        animation.currentTime=duration*.6;
        window.switchAnimation=animation;resolve({before,duration,samples,property:animation.transitionProperty});
      };requestAnimationFrame(check);
    });
  });
  await control.click();
  const sample=await page.evaluate(()=>window.switchSample);
  const [start,middle,bounce,end]=sample.samples.map(item=>item.x),direction=Math.sign(end-start);
  assert.ok(Math.abs(start-sample.before)<1,`${name}: motion begins at the old position`);
  assert.ok(direction*(middle-start)>1&&direction*(middle-end)<0,`${name}: intermediate slide is visible`);
  assert.ok(direction*(bounce-end)>.25,`${name}: thumb overshoots then settles`);
  assert.ok(sample.duration>=300,`${name}: the spring is visible`);
  await control.screenshot({path:path.join(output,name+'-bounce.png')});
  await page.evaluate(()=>window.switchAnimation.finish());
  return sample;
}

async function sampleMenu(page,triggerSelector,menuSelector,name,output) {
  await page.locator(triggerSelector).click();
  const menu=page.locator(menuSelector).filter({visible:true});
  const sample=await menu.evaluate(async menu=>{
    await new Promise(requestAnimationFrame);
    const animation=menu.getAnimations()[0];if(!animation)throw Error('No menu reveal: '+menu.className);
    animation.pause();const duration=Number(animation.effect.getTiming().duration),samples=[];
    for(const fraction of [0,.35,1]){animation.currentTime=duration*fraction;const style=getComputedStyle(menu);samples.push({fraction,clip:style.clipPath,opacity:Number(style.opacity)});}
    animation.currentTime=duration*.35;window.menuAnimation=animation;
    return {duration,samples,portalled:menu.parentElement===document.body};
  });
  assert.match(sample.samples[0].clip,/100%/,'dropdown begins fully folded');
  assert.notEqual(sample.samples[1].clip,sample.samples[0].clip,'dropdown progressively unfolds');
  assert.notEqual(sample.samples[1].clip,sample.samples[2].clip,'dropdown has a visible intermediate reveal');
  await page.screenshot({path:path.join(output,name+'-unfold.png')});
  await page.evaluate(()=>window.menuAnimation.finish());
  await page.keyboard.press('Escape');
  sample.close=await page.locator(menuSelector).evaluate(async menu=>{
    await new Promise(requestAnimationFrame);
    const animation=menu.getAnimations()[0];if(!animation)throw Error('No menu collapse: '+menu.className);
    animation.pause();const duration=Number(animation.effect.getTiming().duration),samples=[];
    for(const fraction of [0,.35,.999]){animation.currentTime=duration*fraction;const style=getComputedStyle(menu);samples.push({fraction,clip:style.clipPath,opacity:Number(style.opacity)});}
    const inert=menu.inert,ariaHidden=menu.getAttribute('aria-hidden');animation.finish();return {duration,samples,inert,ariaHidden};
  });
  assert.ok((sample.close.samples[2].clip.match(/[\d.]+(?=%)/g)||[]).some(value=>Number(value)>99),'dropdown collapses towards the same trigger edge');
  assert.notEqual(sample.close.samples[0].clip,sample.close.samples[1].clip,'collapse has visible intermediate geometry');
  assert.equal(sample.close.inert,true,'outgoing menu cannot receive clicks');
  assert.equal(sample.close.ariaHidden,'true','outgoing menu is removed from accessibility while closing');
  await page.waitForTimeout(200);
  assert.equal(await page.locator('[data-lume-motion-closing]').count(),0,'collapsed menu releases outgoing pixels');
  return sample;
}

test('actual management pages animate every switch family and both dropdown implementations',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:90000,
},async()=>{
  const output=fileURLToPath(new URL('../../../build-artifacts/switch-dropdown-motion-20261127',import.meta.url));
  const harness=await createBrowserHarness(output),report=[];
  try {
    for(const theme of ['dark-violet','light-blue']) {
      const page=await harness.browser.newPage({viewport:{width:1536,height:1000},reducedMotion:'no-preference'}),errors=[];
      page.on('pageerror',error=>errors.push(error.message));
      try {
        await page.addInitScript(installHost,{defaults:defaultIslandNotificationPreferences(),theme});
        await page.goto(harness.origin);
        await page.locator('[data-view="desktopBeauty"]').click();
        const record={theme};report.push(record);
        record.card=await sampleSwitch(page,'[data-action="dock-toggle"]',theme+'-card',output);
        record.cardOff=await sampleSwitch(page,'[data-action="dock-toggle"]',theme+'-card-off',output);
        await page.locator('[data-open="dock"]').click();
        record.component=await sampleSwitch(page,'[data-action="dock-reflection"]',theme+'-component',output);
        record.componentOff=await sampleSwitch(page,'[data-action="dock-reflection"]',theme+'-component-off',output);
        await page.evaluate(()=>motionRegression.navigate('applicationSettings'));
        await page.locator('[data-settings-section="performance"]').click();
        record.application=await sampleSwitch(page,'[data-performance-setting="restartAfterLockScreen"]',theme+'-application',output);
        record.applicationOff=await sampleSwitch(page,'[data-performance-setting="restartAfterLockScreen"]',theme+'-application-off',output);
        record.choice=await sampleMenu(page,'[data-setting="language"] + [data-settings-choice-trigger]','.settings-choice-popup',theme+'-choice',output);
        assert.equal(record.choice.portalled,true,'language dropdown exercises the body portal');
        await page.evaluate(()=>motionRegression.navigate('dynamicIsland'));
        await page.locator('[data-tab="settings"]').click();
        record.island=await sampleSwitch(page,'[data-action="dynamicIsland-autoHide"]',theme+'-island',output);
        record.islandOff=await sampleSwitch(page,'[data-action="dynamicIsland-autoHide"]',theme+'-island-off',output);
        record.settingSelect=await sampleMenu(page,'#dynamicIsland-layer','#dynamicIsland-layer-options',theme+'-setting-select',output);
        await page.locator('[data-tab="notifications"]').click();
        record.notification=await sampleSwitch(page,'[data-island-notification-key="waterEnabled"]',theme+'-notification',output);
        record.notificationOff=await sampleSwitch(page,'[data-island-notification-key="waterEnabled"]',theme+'-notification-off',output);
        await page.emulateMedia({reducedMotion:'reduce'});
        record.reduced=await page.locator('[data-island-notification-key="waterEnabled"] span').evaluate(node=>getComputedStyle(node).transitionDuration);
        assert.equal(record.reduced,'0s','reduced motion remains supported');
        assert.deepEqual(errors,[]);
      } finally {await page.close();}
    }
    await writeFile(path.join(output,'motion-samples.json'),JSON.stringify(report,null,2));
  } finally {await harness.close();}
});

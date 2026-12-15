import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {writeFile} from 'node:fs/promises';
import {createBrowserHarness} from './component-settings-browser.mjs';
import {defaults} from '../island-tools-protocol.js';

function installHost({theme,preferences}) {
  const listeners=new Set(),commands=[];let watching=false;
  const settings={version:1,type:'app-settings-state',revision:1,language:'zh-CN',uiTheme:theme,interfaceScale:68,
    performanceSettings:{fullscreenBehavior:'ignore',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'},autostart:false,busy:false,error:'',update:{status:'idle',version:'',progress:0}};
  const island={version:1,type:'dynamicIsland-state',enabled:false,running:false,locked:true,expanded:false,
    focusing:false,finished:false,remaining:0,hideFullscreen:true,topmost:false,hover:false,autoHide:false,
    size:'standard',material:'none',shape:'capsule',leftWidget:0,rightWidget:0,screen:1,screens:[1],
    loadStatus:'loaded',error:'',result:'snapshot',saved:false};
  let tools={version:1,type:'island-tools-state',preferences,revision:1,items:[
    {id:'1',kind:'text',label:'会议安排',text:'下午三点讨论设计',detail:'9 个字符'},
    {id:'2',kind:'files',label:'设计稿.png',text:'',detail:'1 个文件 · PNG'},
    {id:'3',kind:'image',label:'图片',text:'',detail:'640 × 480'},
  ],stashCount:4,result:'snapshot',saved:false,error:''};
  const emit=data=>listeners.forEach(listener=>listener({data}));
  const snapshot=()=>emit({...tools,result:'snapshot',saved:false,error:'',items:watching?tools.items:[]});
  window.toolsEntry={commands,getState:()=>tools,isWatching:()=>watching,
    navigate:page=>emit({version:1,type:'navigate',page}),
    record(item) {if(!tools.preferences.clipboardEnabled)return;tools={...tools,revision:tools.revision+1,items:[item,...tools.items].slice(0,tools.preferences.clipboardLimit)};if(watching)snapshot();},
  };
  window.chrome={webview:{addEventListener:(_,listener)=>listeners.add(listener),removeEventListener:(_,listener)=>listeners.delete(listener),postMessage(command) {
    commands.push(command);
    if(command==='v1|ready')queueMicrotask(()=>[settings,island,
      {version:1,type:'account-state',revision:1,status:'signed-out',busy:false,error:'',profile:null},
      {version:1,type:'wallpaper-state',revision:1,status:'idle',error:'',loadStatus:'fresh',playerAvailable:true,catalogStatus:'ready',catalogError:'',likedIds:[],catalog:[],library:[],displays:[],download:{id:'',status:'idle',received:0,total:0,error:''},pauseFullscreen:false},
    ].forEach(emit));
    if(command?.scope==='app-settings'&&command.action==='snapshot')queueMicrotask(()=>emit(settings));
    if(command?.scope!=='island-tools')return;
    if(command.action==='watch') {watching=command.value;queueMicrotask(snapshot);return;}
    if(command.action==='snapshot') {queueMicrotask(snapshot);return;}
    setTimeout(()=>{
      let result='snapshot',saved=false;
      if(command.action==='set') {tools={...tools,preferences:{...tools.preferences,[command.key]:command.value}};result='applied';saved=true;}
      if(command.action==='copy')result='copied';
      if(command.action==='remove') {tools={...tools,items:tools.items.filter(item=>item.id!==command.id)};result='removed';saved=true;}
      tools={...tools,revision:tools.revision+1,result,saved,error:''};emit(tools);
    },45);
  }}};
}

test('production app watches live tools history and renders matte catalog cards',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:60000,
},async()=>{
  const output=process.env.LUME_TOOLS_ENTRY_BROWSER_OUTPUT||fileURLToPath(new URL('../../../build-artifacts/island-tools-entry-20261128/',import.meta.url));
  const harness=await createBrowserHarness(output),report=[];
  try {
    for(const theme of ['dark-violet','light-blue']) {
      const page=await harness.browser.newPage({viewport:{width:1536,height:1000},reducedMotion:'no-preference'}),errors=[];
      page.on('pageerror',error=>errors.push(error.message));
      try {
        await page.addInitScript(installHost,{theme,preferences:defaults()});await page.goto(harness.origin);
        await page.locator('[data-view="desktopBeauty"]').click();
        if(theme==='dark-violet') {
          await page.mouse.move(1500,950);await page.waitForTimeout(300);
          const cards=await page.locator('.Card').evaluateAll(cards=>cards.map(card=>
            [null,'::before','::after'].map(part=>getComputedStyle(card,part).backgroundImage).join(' ')));
          assert.ok(cards.length>0);
          for(const card of cards) {
            assert.doesNotMatch(card,/black-texture\.webp/);
            assert.match(card,/gradient\(/,'the matte surface retains tonal variation');
          }
          report.push({theme,cards});await page.screenshot({path:path.join(output,'dark-desktop-beauty.png')});
        }
        await page.evaluate(()=>toolsEntry.navigate('dynamicIsland'));
        const navigation=await page.locator('[data-settings-scope="dynamicIsland"] [role="tab"]').evaluateAll(nodes=>nodes.map(node=>node.dataset.tab));
        assert.ok(navigation.indexOf('tools')===navigation.indexOf('notifications')+1);assert.ok(navigation.indexOf('settings')===navigation.indexOf('tools')+1);
        assert.equal(await page.evaluate(()=>toolsEntry.commands.filter(command=>command?.scope==='island-tools').length),0,'no history subscription before tools is visible');
        await page.locator('[data-tab="tools"]').click();
        await page.waitForFunction(()=>window.toolsEntry.isWatching()&&document.querySelectorAll('[data-island-tool-item]').length===3);
        assert.deepEqual(await page.evaluate(()=>toolsEntry.commands.find(command=>command?.scope==='island-tools')),{version:1,scope:'island-tools',action:'watch',value:true});
        await page.evaluate(()=>window.toolsPageRoot=document.querySelector('[data-island-tools]'));
        for(const key of ['clipboardEnabled','stashEnabled']) {
          await page.locator('[data-island-tool-key="'+key+'"]').click();
          await page.waitForFunction(key=>toolsEntry.getState().preferences[key]===false&&document.querySelector('[data-island-tools]').getAttribute('aria-busy')==='false',key);
          assert.equal(await page.locator('[data-island-tool-key="'+key+'"]').getAttribute('aria-checked'),'false');
          assert.equal(await page.locator('[data-island-tool-item]').count(),3,'switches keep retained history');
          assert.equal(await page.locator(key==='clipboardEnabled'?'[data-island-tool-clipboard-settings]':'[data-island-tool-stash-settings]').isHidden(),true);
        }
        await page.locator('[data-island-tool-key="clipboardEnabled"]').click();
        await page.waitForFunction(()=>toolsEntry.getState().preferences.clipboardEnabled&&document.querySelector('[data-island-tool-clipboard-settings]').hidden===false);
        const limit=page.locator('#island-tools-limit');await limit.fill('50');await limit.blur();
        await page.waitForFunction(()=>toolsEntry.getState().preferences.clipboardLimit===50&&document.querySelector('[data-island-tools]').getAttribute('aria-busy')==='false');
        assert.equal(await limit.inputValue(),'50');
        await page.locator('[data-island-tool-action="copy"][data-island-tool-id="2"]').click();
        await page.waitForFunction(()=>document.querySelector('[data-island-tool-status]').textContent==='已拷贝');
        await page.locator('[data-island-tool-action="remove"][data-island-tool-id="1"]').click();
        await page.waitForFunction(()=>document.querySelectorAll('[data-island-tool-item]').length===2);
        assert.equal(await page.evaluate(()=>window.toolsPageRoot===document.querySelector('[data-island-tools]')),true,'host echoes update the existing production page');
        await page.evaluate(()=>toolsEntry.record({id:'4',kind:'text',label:'新的文本',text:'实时进入历史列表',detail:'8 个字符'}));
        await page.waitForFunction(()=>!!document.querySelector('[data-island-tool-item="4"]'));
        assert.equal(await page.evaluate(()=>window.toolsPageRoot===document.querySelector('[data-island-tools]')),true,'live history preserves the route root');
        await page.mouse.move(1500,950);await page.waitForTimeout(400);
        await page.screenshot({path:path.join(output,theme+'-tools.png')});
        const view=await page.locator('[data-island-tools]').evaluate(node=>({color:getComputedStyle(node).color,background:getComputedStyle(node.querySelector('.settings-group__body')).backgroundColor,overflow:node.scrollWidth>node.clientWidth+1}));
        assert.equal(view.overflow,false);
        assert.equal(await page.evaluate(()=>document.documentElement.dataset.uiTheme),'dark-violet');
        assert.equal(view.background,'rgb(25, 27, 32)');
        await page.locator('[data-tab="settings"]').click();
        assert.equal(await page.evaluate(()=>toolsEntry.isWatching()),false);
        assert.deepEqual(await page.evaluate(()=>toolsEntry.commands.filter(command=>command?.scope==='island-tools').at(-1)),{version:1,scope:'island-tools',action:'watch',value:false});
        const hiddenCount=await page.evaluate(()=>toolsEntry.commands.filter(command=>command?.scope==='island-tools').length);
        await page.evaluate(()=>toolsEntry.record({id:'5',kind:'text',label:'隐藏时拷贝',text:'返回工具页后展示',detail:'8 个字符'}));await page.waitForTimeout(150);
        assert.equal(await page.evaluate(()=>toolsEntry.commands.filter(command=>command?.scope==='island-tools').length),hiddenCount,'hidden tools do not poll');
        await page.locator('[data-tab="tools"]').click();await page.waitForFunction(()=>!!document.querySelector('[data-island-tool-item="5"]'));
        report.push({theme,navigation,view,commands:await page.evaluate(()=>toolsEntry.commands.filter(command=>command?.scope==='island-tools')),errors});
        assert.deepEqual(errors,[]);
      } finally {await page.close();}
    }
  } finally {await writeFile(path.join(output,'entry-results.json'),JSON.stringify(report,null,2));await harness.close();}
});

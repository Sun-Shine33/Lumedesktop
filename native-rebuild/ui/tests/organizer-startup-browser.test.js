import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness,createFixturePage} from './component-settings-browser.mjs';
import {validHostMessage} from '../bridge.js';

const output=process.env.LUME_ORGANIZER_BROWSER_OUTPUT||fileURLToPath(
  new URL('../../../build-artifacts/organizer-capacity-20261109/browser/',import.meta.url));

test('真实 Edge：收纳开关即时反馈、等待状态、失败回滚与关闭',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:60000,
},async()=>{
  const harness=await createBrowserHarness(path.join(output,'startup'));
  try {
    for(const viewport of [{width:1280,height:720},{width:680,height:864}]) {
      const fixture=await createFixturePage(harness,viewport);
      const {page}=fixture;
      try {
        await page.evaluate(()=>{componentFixture.prepare('organizer');componentFixture.navigate('organizer');});
        await page.locator('[data-action="back"]').click();
        const toggle=page.locator('[data-action="organizer-toggle"]');
        const label=page.locator('[data-organizer-pending]');
        for(const {enabled,fail} of [{enabled:true,fail:true},{enabled:true,fail:false},{enabled:false,fail:false}]) {
          await toggle.click();
          assert.equal(await toggle.getAttribute('aria-checked'),String(enabled));
          assert.equal(await toggle.getAttribute('aria-busy'),'true');
          assert.equal(await toggle.isDisabled(),true);
          assert.equal(await label.isVisible(),true);
          assert.match(await label.textContent(),enabled?/正在开启/:/正在关闭/);
          const bounds=await label.boundingBox(),switchBounds=await toggle.boundingBox();
          assert.ok(bounds.x>=0 && bounds.x+bounds.width<switchBounds.x,'等待文字与开关不能重叠');
          await page.clock.runFor(1500);
          assert.equal(await toggle.getAttribute('aria-checked'),String(enabled),'慢回执期间保持用户请求');
          if(enabled&&!fail)await page.screenshot({path:path.join(harness.output,`${viewport.width}-organizer-starting.png`),animations:'disabled'});
          await page.evaluate(fail=>componentFixture.reply('organizer',fail),fail);
          assert.equal(await toggle.getAttribute('aria-checked'),String(fail?!enabled:enabled));
          assert.equal(await toggle.isEnabled(),true);
          assert.equal(await toggle.getAttribute('aria-busy'),'false');
          assert.equal(await label.isVisible(),false);
        }
        for(const key of ['errors','consoleErrors','remoteRequests','failedRequests','httpErrors'])
          assert.deepEqual(fixture.report[key],[],`浏览器 ${key}`);
        for(const file of ['/app.js','/app.css','/organizer.js','/state.js'])
          assert.ok(fixture.report.localRequests.includes(file),`使用真实 ${file}`);
      } finally {await fixture.context.close();}
    }
  } finally {await harness.close();}
});

function capacityFixture({language}) {
  const listeners=new Set(),commands=[],received=[];
  let pending=null;
  const state={version:1,type:'organizer-state',enabled:true,running:true,locked:false,
    material:'liquid-glass',materialStatus:'inactive',loadStatus:'loaded',error:'',width:260,height:44,
    result:'snapshot',saved:false,title:'Desktop collection',count:73,mode:'collapsed',layout:'icons',iconScale:70,
    collections:[{id:'default',title:'Desktop collection',enabled:true,running:true,count:73}]};
  const emit=data=>{received.push(data);listeners.forEach(listener=>listener({data}));};
  const snapshot=()=>emit({...state,collections:state.collections.map(collection=>({...collection})),result:'snapshot',saved:false,error:''});
  window.organizerCapacityFixture={commands,received,state,
    count(value){state.count=value;state.collections[0].count=value;snapshot();},
    navigate(){emit({version:1,type:'navigate',page:'organizer'});},
    reply(fail=false){
      if(pending===null)throw new Error('No organizer request is pending');
      if(!fail){
        state[pending.key]=pending.value;
        if(pending.key==='enabled'){
          state.running=pending.value;state.collections[0].enabled=state.collections[0].running=pending.value;
        }
      }
      pending=null;
      emit({...state,collections:state.collections.map(collection=>({...collection})),result:'applied',saved:!fail,error:fail?'save':''});
    },
  };
  window.chrome={webview:{addEventListener:(_,listener)=>listeners.add(listener),removeEventListener:(_,listener)=>listeners.delete(listener),
    postMessage(command){
      commands.push(command);
      if(command==='v1|ready')queueMicrotask(()=>{
        emit({version:1,type:'app-settings-state',revision:1,language,performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'},autostart:false,busy:false,error:'',update:{status:'idle',version:'',progress:0}});
        snapshot();organizerCapacityFixture.navigate();
      });
      else if(typeof command==='string'&&/^v1\|organizer\|(enabled|material|iconScale)\|/.test(command)){
        if(pending!==null)throw new Error('Duplicate organizer request while busy');
        const [,scope,key,value]=command.split('|');
        if(scope!=='organizer')throw new Error('Unexpected component command');
        pending={key,value:key==='enabled'?value==='true':key==='iconScale'?Number(value):value};
      }
    },
  }};
}

test('真实 Edge：中英文折叠收纳的大数量回执解除等待，材质及图标设置可保存回滚',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:90000,
},async t=>{
  const harness=await createBrowserHarness(path.join(output,'settings'));
  try {
    for(const language of ['zh-CN','en'])for(const width of [1536,680])await t.test(`${language} ${width}`,async()=>{
      const page=await harness.browser.newPage({viewport:{width,height:864}});
      const report={language,width,geometry:{mode:'collapsed',width:260,height:44},counts:[],controls:[],errors:[],failedRequests:[]};harness.report.viewports.push(report);
      page.on('pageerror',error=>report.errors.push(error.message));
      page.on('response',response=>{if(response.status()>=400)report.failedRequests.push(response.url());});
      try {
        await page.addInitScript(capacityFixture,{language});await page.goto(harness.origin);
        let iconScale=70,material='liquid-glass';
        const checkSettings=async count=>{
          const panel=page.locator('[data-settings-scope="organizer"]');await panel.waitFor();
          assert.doesNotMatch(await panel.textContent(),/已收纳项目|Collected items|\d+ 个项目|\d+ items?/);
          assert.equal(await panel.locator('.setting-row').count(),2);
          assert.equal(await panel.locator('#organizer-material').count(),1);
          assert.equal(await panel.locator('#organizer-icon-scale').inputValue(),String(iconScale));
          assert.equal(await panel.locator('[data-action="organizer-reset"]').isEnabled(),true);
          assert.equal(await panel.locator('.settings-component-title').textContent(),language==='en'?'Icon organizer':'图标收纳');
          assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth),false);
          await page.evaluate(()=>document.fonts.ready);
          await page.screenshot({path:path.join(harness.output,`${language}-${width}-count-${count}.png`),fullPage:true,animations:'disabled'});
        };
        await checkSettings(73);
        let enabled=true;
        for(const count of [121,1001,10000]){
          await page.evaluate(count=>organizerCapacityFixture.count(count),count);
          await page.locator('[data-settings-scope="organizer"] [data-action="back"]').click();
          const toggle=page.locator('[data-action="organizer-toggle"]');await toggle.waitFor();
          assert.equal(await toggle.getAttribute('aria-checked'),String(enabled));
          await toggle.click();
          assert.equal(await toggle.getAttribute('aria-checked'),String(!enabled));
          assert.equal(await toggle.getAttribute('aria-busy'),'true');
          assert.equal(await toggle.isDisabled(),true);
          const fail=count===10000;
          await page.evaluate(fail=>organizerCapacityFixture.reply(fail),fail);
          if(!fail)enabled=!enabled;
          assert.equal(await toggle.getAttribute('aria-checked'),String(enabled));
          assert.equal(await toggle.getAttribute('aria-busy'),'false','large native counts must not leave the card waiting');
          assert.equal(await toggle.isEnabled(),true);
          assert.equal(await page.locator('[data-organizer-pending]').isVisible(),false);
          if(fail){
            await toggle.click();await page.evaluate(()=>organizerCapacityFixture.reply());enabled=!enabled;
            assert.equal(await toggle.getAttribute('aria-busy'),'false','retry with the same large count also completes');
            assert.equal(await toggle.getAttribute('aria-checked'),String(enabled));
          }
          await page.evaluate(()=>organizerCapacityFixture.navigate());await checkSettings(count);
          const materialControl=page.locator('#organizer-material'),slider=page.locator('#organizer-icon-scale');
          const nextMaterial=material==='liquid-glass'?'frosted-glass':'liquid-glass';
          await materialControl.click();
          await page.locator(`[data-select-owner="organizer-material"][data-select-value="${nextMaterial}"]`).click();
          assert.equal(await page.evaluate(()=>organizerCapacityFixture.commands.at(-1)),`v1|organizer|material|${nextMaterial}`);
          assert.equal(await materialControl.isDisabled(),true);
          assert.equal(await slider.getAttribute('aria-disabled'),'true');
          await page.evaluate(count=>organizerCapacityFixture.count(count),count);
          assert.equal(await materialControl.isDisabled(),true,'a compact snapshot cannot settle an outstanding settings write');
          await page.evaluate(()=>organizerCapacityFixture.reply());material=nextMaterial;
          assert.equal(await materialControl.isEnabled(),true);
          assert.equal(await slider.getAttribute('aria-disabled'),'false');
          const nextScale=iconScale+7,number=page.locator('#organizer-icon-scale-number');
          await number.fill(String(nextScale));await number.press('Enter');
          assert.equal(await page.evaluate(()=>organizerCapacityFixture.commands.at(-1)),`v1|organizer|iconScale|${nextScale}`);
          assert.equal(await slider.getAttribute('aria-disabled'),'true');
          assert.equal(await page.locator('[data-action="organizer-reset"]').isDisabled(),true);
          await page.evaluate(fail=>organizerCapacityFixture.reply(fail),fail);
          if(!fail)iconScale=nextScale;
          assert.equal(await slider.inputValue(),String(iconScale),'compact reply keeps the confirmed or rolled-back icon size');
          assert.equal(await slider.getAttribute('aria-disabled'),'false');
          assert.equal(await number.inputValue(),String(iconScale));
          assert.equal(await page.locator('[data-action="organizer-reset"]').isEnabled(),true);
          if(fail){
            assert.equal(await page.locator('[data-settings-scope="organizer"] .status[role="alert"]').isVisible(),true);
            await number.fill(String(nextScale));await number.press('Enter');
            await page.evaluate(()=>organizerCapacityFixture.reply());iconScale=nextScale;
            assert.equal(await slider.inputValue(),String(iconScale));
            assert.equal(await slider.getAttribute('aria-disabled'),'false','retry with a compact reply unlocks settings');
          }
          await checkSettings(count);
          report.controls.push({count,material,iconScale,saved:true,failureRollback:fail});
          report.counts.push({count,enabled,saved:true,failureRollback:fail});
        }
        const messages=await page.evaluate(()=>organizerCapacityFixture.received);
        for(const message of messages)assert.equal(validHostMessage(message),true,'all synthetic host messages use the production validator');
        const countMessages=messages.filter(message=>message.type==='organizer-state');
        assert.ok(countMessages.length>0);
        assert.ok(countMessages.every(message=>message.mode==='collapsed'&&message.width===260&&message.height===44),
          'every large-count snapshot and settings reply retains the exact native strip geometry');
        for(const count of [121,1001,10000])assert.ok(countMessages.some(message=>message.count===count&&message.collections[0].count===count&&message.result==='applied'));
        assert.deepEqual(report.errors,[]);assert.deepEqual(report.failedRequests,[]);report.passed=true;
      }catch(error){report.error=error.message;throw error;}
      finally{await page.close();}
    });
  }finally{await harness.close();}
});

test('真实 Edge：收纳合并、分开和新建后均可切换到对应组件',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:60000,
},async()=>{
  const harness=await createBrowserHarness(path.join(output,'instance-selection'));
  let fixture;
  try {
    fixture=await createFixturePage(harness,{width:1280,height:720});
    const {page}=fixture;
    const panel=page.locator('[data-settings-scope="organizer"]');
    const selector=panel.locator('[data-settings-instances="organizer"]');
    const scale=panel.locator('#organizer-icon-scale');
    const title=panel.locator('[data-organizer-title]');
    const desktop={id:'default',title:'桌面',count:21,enabled:true,running:true};
    const files={id:'12345678-1234-1234-1234-1234567890ab',title:'文件',count:4,enabled:true,running:true};
    const added={id:'dbb721d8-c09c-4f6e-a97f-6c39374bc320',title:'新增收纳',count:0,enabled:true,running:true};
    const snapshot=(collections,instance,iconScale,material)=>{
      const {id,title,count}=collections[instance-1];
      return {version:1,type:'organizer-state',enabled:true,running:true,locked:false,
        material,materialStatus:'inactive',loadStatus:'loaded',error:'',width:260,height:680,
        result:'snapshot',saved:false,title,count,mode:'expanded',layout:'icons',iconScale,
        instance,instances:collections.length,selectedCollectionId:id,collections};
    };
    const two=[desktop,files],three=[desktop,files,added];
    const merged=[snapshot(two,1,70,'liquid-glass'),snapshot(two,2,70,'liquid-glass')];
    const split=[snapshot(two,1,70,'liquid-glass'),snapshot(two,2,105,'none')];
    const created=[snapshot(three,1,70,'liquid-glass'),snapshot(three,2,105,'none'),snapshot(three,3,85,'frosted-glass')];
    const checkSelection=async expected=>{
      const selected=selector.locator('[role="tab"][aria-selected="true"]');
      assert.equal(await selected.count(),1);
      assert.equal(await selected.getAttribute('data-action'),`organizer-instance-${expected.instance}`);
      assert.equal(await scale.inputValue(),String(expected.iconScale));
      assert.equal(await title.isVisible(),true);
      assert.equal(await title.textContent(),expected.title);
      assert.equal(await panel.locator(`#organizer-material-options [data-select-value="${expected.material}"]`)
        .getAttribute('aria-selected'),'true');
    };
    const selectInstance=async expected=>{
      await selector.locator(`[data-action="organizer-instance-${expected.instance}"]`).click();
      const {command,reply}=await page.evaluate(()=>({command:componentFixture.commands.at(-1),
        reply:componentFixture.received.filter(message=>message.type==='organizer-state').at(-1)}));
      assert.equal(command,`v1|organizer|instance|${expected.instance}`);
      assert.equal(validHostMessage(reply),true,`WebView 应接受 ${expected.title} 的收纳状态`);
      assert.equal(reply.selectedCollectionId,expected.selectedCollectionId);
      assert.equal(reply.title,expected.title);
      assert.equal(reply.count,expected.count);
      assert.deepEqual(reply.collections[0],desktop,'切换时原有桌面收纳的名称和数量不变');
      await checkSelection(expected);
    };
    await page.evaluate(snapshots=>{
      componentFixture.organizerInstances(snapshots);
      componentFixture.navigate('organizer');
    },merged);
    await panel.waitFor({state:'visible'});
    assert.equal(await selector.isVisible(),true,'合并的两个收纳都可选');
    assert.equal(await selector.getByRole('tab').count(),2);
    await checkSelection(merged[0]);
    await selectInstance(merged[1]);
    await selectInstance(merged[0]);

    await page.evaluate(snapshots=>componentFixture.organizerInstances(snapshots),split);
    assert.equal(await selector.getByRole('tab').count(),2);
    await selectInstance(split[1]);
    await selectInstance(split[0]);

    await page.evaluate(snapshots=>componentFixture.organizerInstances(snapshots),created);
    assert.equal(await selector.getByRole('tab').count(),3,'页面已打开时也会显示新建收纳');
    await selectInstance(created[2]);
    await page.setViewportSize({width:680,height:864});
    const renamed={...added,title:'<img src="never.png"> & 文件 '+ '很长的收纳名称'.repeat(6)};
    const renamedSnapshot=snapshot([desktop,files,renamed],3,85,'frosted-glass');
    assert.equal(validHostMessage(renamedSnapshot),true);
    await page.evaluate(message=>componentFixture.receive(message),renamedSnapshot);
    await checkSelection(renamedSnapshot);
    assert.equal(await title.locator('img').count(),0,'收纳名作为文本显示');
    assert.equal(await panel.locator('[data-action="organizer-rename"]').count(),0);
    assert.equal((await title.locator('..').textContent()).trim(),renamed.title);
    const titleBounds=await title.boundingBox(),rowBounds=await title.locator('..').boundingBox();
    assert.ok(Math.abs(titleBounds.x-rowBounds.x)<=1&&titleBounds.x+titleBounds.width<=680,
      '窄窗口的长名称仍在名称行左侧');
    const input=panel.locator('[data-organizer-title-input]');
    const renameCommands=()=>page.evaluate(()=>componentFixture.commands.filter(command=>
      typeof command==='string'&&command.startsWith('v1|organizer|rename|')));
    const expectRename=async name=>assert.equal((await renameCommands()).at(-1),
      `v1|organizer|rename|${added.id}|${Buffer.from(name,'utf8').toString('hex')}`);
    const replyRename=async name=>{
      const response={...snapshot([desktop,files,{...added,title:name}],3,85,'frosted-glass'),result:'applied',saved:true};
      assert.equal(validHostMessage(response),true);
      await page.evaluate(message=>componentFixture.receive(message),response);
      await checkSelection(response);
    };
    await title.click();
    assert.equal(await input.isVisible(),false,'普通单击只聚焦名称');
    await title.dblclick();
    assert.equal(await input.inputValue(),renamed.title);
    assert.equal(await input.evaluate(element=>element===document.activeElement),true);
    const enterName='新名称 windows | "A"';
    await input.fill(enterName);
    await input.press('Enter');
    await expectRename(enterName);
    assert.equal(await title.textContent(),renamed.title,'保存回执到达前仍显示原名');
    await replyRename(enterName);

    await title.press('F2');
    await input.fill('取消的名称');
    await input.press('Escape');
    assert.equal(await title.textContent(),enterName);
    assert.equal((await renameCommands()).length,1);
    await title.press('Enter');
    const blurName='失焦保存的名称';
    await input.fill(blurName);
    await input.press('Tab');
    await expectRename(blurName);
    await replyRename(blurName);

    await title.press('F2');
    await input.fill('切换前未完成的草稿');
    await page.evaluate(message=>componentFixture.receive(message),created[1]);
    assert.equal(await input.isVisible(),false);
    assert.equal((await renameCommands()).length,2,'原生切换上下文时取消旧草稿');
    await selectInstance(created[1]);
    await selectInstance(created[0]);

    const all=[...three,...Array.from({length:61},(_,index)=>({
      id:`00000000-0000-0000-0000-${String(index+4).padStart(12,'0')}`,
      title:`收纳 ${index+4}`,count:index+4,enabled:true,running:true,
    }))];
    const capacity=all.map((_,index)=>snapshot(all,index+1,70,'liquid-glass'));
    await page.evaluate(snapshots=>componentFixture.organizerInstances(snapshots),capacity);
    assert.equal(await selector.getByRole('tab').count(),64);
    await selectInstance(capacity[63]);
    assert.ok(await selector.evaluate(node=>node.scrollLeft)>0,'切换到末尾后仍可看到当前组件');
    assert.deepEqual(fixture.report.errors,[]);
    assert.deepEqual(fixture.report.remoteRequests,[]);
  } finally {
    await fixture?.context.close();
    await harness.close();
  }
});

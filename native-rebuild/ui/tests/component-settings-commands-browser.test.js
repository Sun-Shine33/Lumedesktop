import test from 'node:test';
import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness,createFixturePage} from './component-settings-browser.mjs';

test('real component controls route selections and number commits through the command controller',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:30000,
},async()=>{
  const output=fileURLToPath(new URL('../../../build-artifacts/decoupling-20261108-final/ui/browser-commands/',import.meta.url));
  const harness=await createBrowserHarness(output);
  const fixture=await createFixturePage(harness,{width:1536,height:864}),{page}=fixture;
  const last=()=>page.evaluate(()=>componentFixture.commands.at(-1));
  try {
    await page.evaluate(()=>{componentFixture.prepare('weather');componentFixture.navigate('weather');});
    await page.locator('#weather-material').click();
    await page.locator('[data-select-owner="weather-material"][data-select-value="liquid-glass"]').click();
    assert.equal(await last(),'v1|weather|material|liquid-glass');
    assert.equal(await page.locator('#weather-material').isEnabled(),false,
      'a pending native request still prevents repeated component choices');

    await page.evaluate(()=>{componentFixture.prepare('minimize');componentFixture.navigate('minimize');});
    const duration=page.locator('#minimize-durationMs');
    const before=await page.evaluate(()=>componentFixture.commands.length);
    await duration.fill('49');await duration.press('Tab');
    assert.equal(await page.evaluate(()=>componentFixture.commands.length),before,'invalid duration emits no native command');
    assert.equal(await duration.inputValue(),'450','invalid duration restores the confirmed value');
    assert.match(await page.locator('#notice').textContent(),/50 到 2000/);
    await duration.fill('50');await duration.press('Tab');
    assert.equal(await last(),'v1|minimize|durationMs|50');

    await page.evaluate(()=>{componentFixture.prepare('icons');componentFixture.navigate('icons');});
    const delay=page.locator('#icons-delay'),previous=await page.evaluate(()=>componentFixture.commands.length);
    await delay.fill('2');await delay.press('Tab');
    assert.equal(await page.evaluate(()=>componentFixture.commands.length),previous,'invalid delay emits no native command');
    assert.equal(await delay.inputValue(),'5');
    await delay.fill('3');await delay.press('Tab');
    assert.equal(await last(),'v1|icons|delay|3');
    assert.deepEqual(fixture.report.errors,[]);
    assert.deepEqual(fixture.report.consoleErrors,[]);
  } finally {await fixture.context.close();await harness.close();}
});

test('weather cascades province, city, and district, then restores saved and legacy locations',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:30000,
},async()=>{
  const output=fileURLToPath(new URL('../../../build-artifacts/weather-city-search/browser/',import.meta.url));
  const harness=await createBrowserHarness(output);
  const fixture=await createFixturePage(harness,{width:800,height:600});
  const {page}=fixture;
  let directoryRequests=0;
  page.on('request',req=>{
    if(new URL(req.url()).pathname.endsWith('/assets/weather/locations.json'))++directoryRequests;
  });
  try {
    await page.evaluate(()=>{componentFixture.prepare('weather');componentFixture.navigate('weather');});
    assert.equal(directoryRequests,0);
    const chooseLocation=async(id,value)=>{
      const trigger=page.locator(`#${id}`).locator('xpath=following-sibling::button[@data-settings-choice-trigger]');
      const popup=page.locator(`#${await trigger.getAttribute('aria-controls')}`);
      await trigger.click();
      await popup.locator(`[data-settings-choice-value="${value}"]`).click();
    };
    const applyDistrict=async(province,city,locationId,locationName)=>{
      await chooseLocation('weather-province',province);
      await page.waitForFunction(name=>[...document.querySelector('#weather-prefecture')?.options||[]]
        .some(option=>option.value===name),city);
      await chooseLocation('weather-prefecture',city);
      await page.waitForFunction(id=>[...document.querySelector('#weather-district')?.options||[]]
        .some(option=>option.value===id),locationId);
      await chooseLocation('weather-district',locationId);
      assert.equal(await page.evaluate(()=>componentFixture.commands.at(-1)),`v1|weather|city|${locationId}`);
      await page.evaluate(id=>{
        const current=componentFixture.received.findLast(message=>message.type==='weather-state');
        componentFixture.receive({...current,city:id,result:'applied',saved:true});
      },locationId);
      await page.waitForFunction(name=>document.querySelector('#weather-city span')?.textContent.includes(name),locationName);
      assert.equal(await page.locator('#weather-province').inputValue(),province);
      assert.equal(await page.locator('#weather-prefecture').inputValue(),city);
      assert.equal(await page.locator('#weather-district').inputValue(),locationId);
    };
    await chooseLocation('weather-location-mode','manual');
    await page.locator('#weather-province').waitFor({state:'attached'});
    await page.waitForFunction(()=>document.querySelector('#weather-province')?.options.length>1);
    assert.equal(directoryRequests,1);
    await chooseLocation('weather-province','广东');
    await page.waitForFunction(()=>[...document.querySelector('#weather-prefecture')?.options||[]].some(option=>option.value==='广州市'));
    await chooseLocation('weather-prefecture','广州市');
    await page.waitForFunction(()=>[...document.querySelector('#weather-district')?.options||[]].some(option=>option.value==='geo-6571345'));
    await chooseLocation('weather-district','geo-6571345');
    assert.equal(await page.evaluate(()=>componentFixture.commands.at(-1)),'v1|weather|city|geo-6571345');
    await page.evaluate(()=>{
      const current=componentFixture.received.findLast(message=>message.type==='weather-state');
      componentFixture.receive({...current,city:'geo-6571345',result:'applied',saved:true});
    });
    await page.waitForFunction(()=>document.querySelector('#weather-city span')?.textContent.includes('荔湾区'));
    assert.equal(await page.locator('#weather-province').inputValue(),'广东');
    assert.equal(await page.locator('#weather-prefecture').inputValue(),'广州市');
    assert.equal(await page.locator('#weather-district').inputValue(),'geo-6571345');
    await page.evaluate(()=>{componentFixture.navigate('clock');componentFixture.navigate('weather');});
    await page.waitForFunction(()=>document.querySelector('#weather-city span')?.textContent.includes('荔湾区'));
    assert.equal(directoryRequests,1);
    await page.evaluate(()=>{
      const current=componentFixture.received.findLast(message=>message.type==='weather-state');
      componentFixture.receive({...current,city:'shanghai',result:'snapshot',saved:false});
    });
    await page.waitForFunction(()=>document.querySelector('#weather-province')?.value==='上海');
    assert.equal(await page.locator('#weather-prefecture').inputValue(),'上海');
    assert.equal(await page.locator('#weather-district').inputValue(),'geo-1796236');
    await applyDistrict('台湾','台北市','geo-1668338','台北市');
    await applyDistrict('台湾','台北市','geo-1668646','大安区');
    await applyDistrict('香港','香港','geo-1818224','元朗区');
    await applyDistrict('澳门','澳门','geo-11875154','花地玛堂区');
    assert.deepEqual(fixture.report.errors,[]);
    assert.deepEqual(fixture.report.consoleErrors,[]);
  } finally {await fixture.context.close();await harness.close();}
});

test('calendar Style 4 routes all materials and restores its own defaults after native acknowledgement',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:30000,
},async()=>{
  const output=fileURLToPath(new URL('../../../build-artifacts/calendar-current-style/browser/',import.meta.url));
  const harness=await createBrowserHarness(output);
  const fixture=await createFixturePage(harness,{width:1536,height:864});
  const {page}=fixture;
  const defaults={enabled:true,running:true,theme:'island',material:'solid',locked:false,
    panelColor:'#000000',textColor:'#ffffff',highlightColor:'#ff453a'};
  let current={...defaults,panelColor:'#172341ac',textColor:'#e0e2e8',highlightColor:'#a0114f'};
  const receive=(calendar,applied=false,materialStatus='inactive')=>page.evaluate(message=>componentFixture.receive(message),{
    version:1,type:'calendar-settings',calendar,materialStatus,loadStatus:'loaded',error:'',saved:applied,result:applied?'applied':'snapshot',
  });
  const material=page.locator('#calendar-material');
  const theme=page.locator('#calendar-theme');
  const reset=page.locator('[data-action="calendar-reset"]');
  const commands=()=>page.evaluate(()=>componentFixture.commands.filter(command=>typeof command==='string'&&command.startsWith('v1|calendar|')));
  try {
    await receive(current);
    await page.evaluate(()=>componentFixture.navigate('calendar'));
    await page.locator('[data-settings-scope="calendar"] [data-tab="settings"]').click();
    for(const [value,label] of [['liquid-glass','液态玻璃'],['frosted-glass','磨砂玻璃'],['solid','普通']]) {
      await material.click();
      await page.locator(`[data-select-owner="calendar-material"][data-select-value="${value}"]`).click();
      assert.equal((await commands()).at(-1),`v1|calendar|material|${value}`);
      await receive(current,false,'native-starting');
      assert.equal(await material.getAttribute('aria-disabled'),'true','background material status does not admit a second request');
      current={...current,material:value};
      await receive(current,true,'native-ready');
      assert.match(await material.textContent(),new RegExp(label));
      assert.match(await theme.textContent(),/样式四/);
    }
    await reset.click();
    assert.equal((await commands()).at(-1),'v1|calendar|reset');
    assert.equal(await reset.getAttribute('aria-disabled'),'true');
    assert.equal(await reset.evaluate(button=>document.activeElement===button),true);
    assert.match(await page.locator('#calendar-panelColor').textContent(),/#172341AC/);
    await receive(defaults,true);
    assert.match(await theme.textContent(),/样式四/);
    assert.match(await page.locator('#calendar-panelColor').textContent(),/#000000/);
    assert.match(await page.locator('#calendar-highlightColor').textContent(),/#FF453A/);
    assert.deepEqual(await commands(),['v1|calendar|material|liquid-glass','v1|calendar|material|frosted-glass','v1|calendar|material|solid','v1|calendar|reset']);
    assert.deepEqual(fixture.report.errors,[]);
  } finally {await fixture.context.close();await harness.close();}
});

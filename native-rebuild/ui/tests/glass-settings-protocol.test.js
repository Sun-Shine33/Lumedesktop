import test from 'node:test';
import assert from 'node:assert/strict';
import {glassComponents,glassDefaults,glassRanges,glassValue,validGlassSettingsCommand,validGlassSettingsState} from '../glass-settings-protocol.js';
import {validHostMessage} from '../bridge.js';

const state=()=>({version:1,type:'glass-settings-state',saved:true,
  components:Object.fromEntries(glassComponents.map(component=>[component,glassDefaults()]))});

test('every component has its own complete set of liquid glass defaults',()=>{
  assert.equal(validHostMessage(state()),true);
  const changed=state();changed.components.dock.refThickness=40;
  assert.equal(validGlassSettingsState(changed),true);
  assert.equal(changed.components.organizer.refThickness,glassRanges.refThickness[3]);
  const missing=state();delete missing.components.weather;
  assert.equal(validGlassSettingsState(missing),false);
  const outside=state();outside.components.dock.blurRadius=500;
  assert.equal(validGlassSettingsState(outside),false);
});

test('glass commands name one component and stay inside the control ranges',()=>{
  assert.equal(validGlassSettingsCommand('snapshot',{}),true);
  assert.equal(validGlassSettingsCommand('reset',{component:'dynamicIsland'}),true);
  assert.equal(validGlassSettingsCommand('reset',{component:'spectrum'}),false);
  assert.equal(validGlassSettingsCommand('set',{component:'dock',key:'refFactor',value:1.4,final:true}),true);
  assert.equal(validGlassSettingsCommand('set',{component:'dock',key:'refFactor',value:9,final:true}),false);
  assert.equal(validGlassSettingsCommand('set',{component:'dock',key:'blurEdge',value:false,final:false}),true);
  assert.equal(validGlassSettingsCommand('set',{component:'dock',key:'refFactor',value:1.4}),false);
  assert.equal(glassValue('refDistance',0.12345),0.123);
  assert.equal(glassValue('shadowExpand',0),2);
});

test('Acrylic colour is atomic and its reset targets only Acrylic',()=>{
  const color={component:'almanac',key:'acrylicColor',value:0x204060,final:false};
  assert.equal(validGlassSettingsCommand('set',color),true);
  for(const value of [-1,0x1000000,0.5,'#204060'])
    assert.equal(validGlassSettingsCommand('set',{...color,value}),false);
  assert.equal(validGlassSettingsCommand('reset',{component:'almanac',target:'acrylic'}),true);
  assert.equal(validGlassSettingsCommand('reset',{component:'almanac',target:'blur'}),false);
  const changed=state();
  changed.components.almanac.acrylicBlur=100;
  assert.equal(validGlassSettingsState(changed),true);
  changed.components.almanac.acrylicBlur=100.5;
  assert.equal(validGlassSettingsState(changed),false);
});

test('real component settings edit and reset the Acrylic controls independently',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:30000,
},async()=>{
  const {fileURLToPath}=await import('node:url');
  const {createBrowserHarness,createFixturePage}=await import('./component-settings-browser.mjs');
  const output=fileURLToPath(new URL('../../../build-artifacts/native-rebuild/acrylic-settings-browser/',import.meta.url));
  const harness=await createBrowserHarness(output);
  try {
    const {context,page,report}=await createFixturePage(harness,{width:1280,height:800});
    try {
      const reply=state();
      reply.components.weather.acrylicOpacity=42;
      reply.components.weather.refThickness=37;
      await page.evaluate(message=>{
        componentFixture.prepare('weather');
        componentFixture.navigate('weather');
        componentFixture.receive(message);
        componentFixture.weatherState=componentFixture.received.find(item=>item.type==='weather-state');
      },reply);
      await page.locator('#weather-material').click();
      await page.locator('[data-select-owner="weather-material"][data-select-value="acrylic"]').click();
      assert.equal(await page.evaluate(()=>componentFixture.commands.at(-1)),'v1|weather|material|acrylic');
      await page.evaluate(()=>componentFixture.receive({
        ...componentFixture.weatherState,material:'acrylic',saved:true,result:'applied',
      }));
      assert.equal(await page.locator('[data-glass-title]').textContent(),'亚克力材质');
      assert.equal(await page.locator('[data-glass-acrylic]').isVisible(),true);
      assert.equal(await page.locator('[data-glass-groups]').isVisible(),false);
      assert.equal(await page.locator('[data-glass-frost]').isVisible(),false);
      const opacity=page.locator('[data-glass-number="acrylicOpacity"]');
      assert.equal(await opacity.inputValue(),'42');
      await opacity.fill('31');
      await opacity.press('Tab');
      const last=()=>page.evaluate(()=>componentFixture.commands.at(-1));
      assert.deepEqual(await last(),{version:1,scope:'glass-settings',action:'set',component:'weather',
        key:'acrylicOpacity',value:31,final:true});
      await page.locator('[data-glass-reset]').click();
      assert.deepEqual(await last(),{version:1,scope:'glass-settings',action:'reset',component:'weather',target:'acrylic'});
      assert.equal(await opacity.inputValue(),'66');
      await page.evaluate(()=>componentFixture.receive({
        ...componentFixture.weatherState,material:'liquid-glass',saved:true,result:'applied',
      }));
      assert.equal(await page.locator('[data-glass-acrylic]').isVisible(),false);
      assert.equal(await page.locator('[data-glass-number="refThickness"]').inputValue(),'37');
      assert.deepEqual(report.errors,[]);
    } finally {await context.close();}
  } finally {await harness.close();}
});

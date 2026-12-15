import test from 'node:test';
import assert from 'node:assert/strict';
import {initialState, reduce} from '../state.js';
import {createWallpaperScrollMemory} from '../wallpaper-navigation.js';
import {enterMusic, leaveMusic} from '../music-navigation.js';

for (const view of ['home','wallpaperOfficial','wallpaperLocal','wallpaperDetail','search']) {
  test(`music returns to ${view} without retaining playback data or duplicating history`,()=>{
    const state={...initialState(),view,history:['home','wallpaperOfficial'],query:'forest',
      wallpaperSearchPage:3,wallpaperSelection:{source:'official',id:'fixture'}};
    state.wallpaperBrowse.official={kind:'image',query:'forest',page:3};
    const memory=createWallpaperScrollMemory(),grid={scrollTop:0};
    const root={querySelector:()=>grid};
    memory.restore(root,state);grid.scrollTop=1250;memory.capture(root);
    let current=state;
    for(let i=0;i<20;i++) {
      current=enterMusic(current);
      assert.equal(current.view,'music');
      assert.equal(enterMusic(current),current,'reentry is idempotent');
      assert.equal(current.wallpaper,state.wallpaper,'no copy of catalog or playback');
      current=leaveMusic(current);
      assert.equal(current.view,view);
      assert.deepEqual(current.history,state.history);
      assert.equal(current.wallpaperBrowse,state.wallpaperBrowse);
      assert.equal(current.wallpaperSelection,state.wallpaperSelection);
      assert.equal(current.query,'forest');
      assert.equal(current.wallpaperSearchPage,3);
      memory.restore(root,current);
      if(['wallpaperOfficial','wallpaperLocal','search'].includes(view))assert.equal(grid.scrollTop,1250);
    }
  });
}

test('the archived player preserves a standalone panel anchor',()=>{
  const directSettings={...initialState(),view:'applicationSettings',history:['home','wallpaperLocal']};
  assert.equal(leaveMusic(enterMusic(directSettings)).view,'wallpaperLocal');
  assert.equal(leaveMusic({...initialState(),view:'music'}).view,'home');
});

test('production navigation rejects the player and opens only desktop music settings',()=>{
  const widgets={...initialState(),view:'widgets',history:['home','desktopBeauty']};
  assert.equal(reduce(widgets,{type:'navigate',view:'music'}),widgets);
  const desktop=reduce(widgets,{type:'navigate',view:'musicDesktop'});
  assert.equal(desktop.view,'musicDesktop');
  assert.deepEqual(desktop.history,['home','desktopBeauty','widgets']);
  assert.deepEqual(reduce(desktop,{type:'back'}),widgets);
});

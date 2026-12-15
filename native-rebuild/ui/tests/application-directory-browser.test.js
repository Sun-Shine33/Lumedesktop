import test from 'node:test';
import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness} from './component-settings-browser.mjs';

test('data folder cancellation, pending migration, errors and applied path in the real settings page',
  {skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:45000}, async()=>{
    const harness=await createBrowserHarness(fileURLToPath(new URL('../../../build-artifacts/native-rebuild/browser/application-directory/',import.meta.url)));
    try {
      const page=await harness.browser.newPage({viewport:{width:800,height:640},reducedMotion:'reduce'});
      page.setDefaultTimeout(5000);
      const current='D:\\Lume\\Data',target='E:\\'+'个人文件\\'.repeat(60)+'Lume $& 数据';
      await page.addInitScript(dataDirectory=>{
        const listeners=new Set(),commands=[];
        let state={version:1,type:'app-settings-state',revision:1,language:'zh-CN',autostart:false,busy:false,error:'',
          dataDirectory,wallpaperDirectory:'D:\\Lume\\Wallpapers',update:{status:'idle',version:'',progress:0},
          performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',batteryBehavior:'ignore',
            powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,
            displayPausePolicy:'per-display',algorithm:'grid'}};
        const send=data=>listeners.forEach(listener=>listener({data}));
        window.folders={commands,reply(fields){state={...state,...fields,revision:state.revision+1};send(state);}};
        window.chrome={webview:{
          addEventListener(type,fn){if(type==='message')listeners.add(fn);},
          removeEventListener(type,fn){if(type==='message')listeners.delete(fn);},
          postMessage(command){
            if(command==='v1|ready')queueMicrotask(()=>{
              send(state);send({version:1,type:'navigate',page:'applicationSettings',section:'general'});
            });
            if(command?.scope==='app-settings'){
              if(command.action.startsWith('choose'))commands.push(command.action);
              queueMicrotask(()=>send(state)); // Cancel returns the same revision.
            }
          },
        }};
      },current);
      await page.goto(harness.origin);
      const data=page.locator('[data-settings-action="chooseDataDirectory"]');
      const wallpaper=page.locator('[data-settings-action="chooseWallpaperDirectory"]');
      const path=page.locator('[data-settings-path="data"]'),notice=page.locator('[data-directory-notice]');
      const error=page.locator('[data-directory-error]');
      const reply=fields=>page.evaluate(fields=>folders.reply(fields),fields);
      const downloads=page.locator('[data-settings-text="wallpaperFolderDescription"]');
      await notice.waitFor();
      assert.match(await notice.textContent(),/设置、待办/);
      assert.match(await downloads.textContent(),/下次启动.*新下载.*已有壁纸不会移动/);
      await data.click();await wallpaper.click();await data.click();
      assert.deepEqual(await page.evaluate(()=>folders.commands),['chooseDataDirectory','chooseWallpaperDirectory','chooseDataDirectory']);
      await data.evaluate(el=>el.scrollIntoView({block:'end'}));
      await reply({pendingDataDirectory:target});
      assert.equal(await path.textContent(),current);
      assert.ok((await notice.textContent()).includes(target));
      assert.match(await notice.textContent(),/完全退出 Lume 再启动/);
      assert.equal(await page.locator('[data-settings-text="dataFolderCancel"]').isVisible(),true);
      assert.equal(await notice.evaluate(el=>el.scrollWidth<=el.clientWidth),true);
      assert.equal(await notice.evaluate(el=>el.getBoundingClientRect().bottom<=
        el.closest('[data-settings-panel]').getBoundingClientRect().bottom+1),true,'new path must be in view');
      await reply({dataDirectoryError:'data-directory-conflict'});
      assert.match(await error.textContent(),/空文件夹/);
      assert.ok((await notice.textContent()).includes(target));
      await reply({language:'zh-TW',dataDirectoryError:'data-directory-unwritable'});
      assert.match(await error.textContent(),/無法寫入/);
      assert.ok((await notice.textContent()).includes(target),'localization must leave the path intact');
      await reply({language:'en',pendingDataDirectory:'',dataDirectoryError:'data-move'});
      assert.match(await error.textContent(),/original folder/);
      assert.equal(await page.locator('[data-settings-text="dataFolderCancel"]').isVisible(),false);
      await reply({dataDirectoryError:'data-directory-unavailable'});
      assert.match(await error.textContent(),/fallback folder.*original drive.*fully quit and restart Lume/);
      assert.match(await downloads.textContent(),/restart Lume.*new wallpapers/);
      await reply({language:'zh-CN'});
      assert.match(await error.textContent(),/本次使用备用目录.*磁盘.*完全退出 Lume 后再启动/);
      await reply({dataDirectory:target,dataDirectoryError:''});
      assert.equal(await path.textContent(),target);
      assert.equal(await error.isVisible(),false);
      assert.equal(await page.locator('[data-setting="autostart"]').isEnabled(),true);
      await reply({busy:true});
      for(const control of [data,wallpaper])assert.equal(await control.getAttribute('aria-disabled'),'true');
    } finally {await harness.close();}
  });

import test from "node:test";
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {fileURLToPath} from "node:url";
import {createBrowserHarness} from "./component-settings-browser.mjs";

test("wallpaper download queue leaves other wallpapers usable",{
  skip:process.env.LUME_UI_BROWSER_TESTS!=="1",timeout:30000,
},async()=>{
  const output=fileURLToPath(new URL("../../../build-artifacts/native-rebuild/wallpaper-download-queue/browser/",import.meta.url));
  const harness=await createBrowserHarness(output);
  try {
    const page=await harness.browser.newPage({viewport:{width:1200,height:780}});
    const errors=[];
    page.on("pageerror",error=>errors.push(error.message));
    const cover=await readFile(new URL("../assets/black-texture.webp",import.meta.url));
    await page.route(/^https:\/\/(?:static\.lumedesktop\.com|lume-wallpaper\.local)\//,route=>
      route.fulfill({contentType:"image/webp",body:cover}));
    await page.addInitScript(()=>{
      const listeners=new Set();
      const catalog=["active","queued","queued-and-apply"].map(id=>({id,title:id,kind:"image",
        thumbnail:`https://static.lumedesktop.com/${id}-thumb.webp`,url:`https://static.lumedesktop.com/${id}.webp`,
        bytes:1000,width:1920,height:1080,libraryId:""}));
      const library=[{id:"cached",title:"Cached wallpaper",kind:"image",thumbnail:"",
        url:"https://lume-wallpaper.local/cached.webp",bytes:1000,missing:false}];
      const displays=[{id:"1",name:"Screen",width:1920,height:1080,primary:true,wallpaperId:"",
        state:"stopped",autoPaused:false,fit:"cover",volume:0,error:""}];
      let state={version:1,type:"wallpaper-state",revision:1,status:"busy",error:"",loadStatus:"loaded",
        playerAvailable:true,catalogStatus:"ready",catalogError:"",catalog,library,displays,
        download:{id:"active",status:"running",received:125,total:1000,error:""},downloadQueue:[],pauseFullscreen:false};
      const emit=data=>listeners.forEach(listener=>listener({data}));
      window.wallpaperCommands=[];
      window.wallpaperSnapshot=fields=>{
        state={...state,...fields,revision:state.revision+1};
        emit(state);
      };
      window.wallpaperProgress=download=>{
        state={...state,download};
        emit({version:1,type:"wallpaper-progress",download});
      };
      window.chrome={webview:{
        addEventListener(type,listener){if(type==="message")listeners.add(listener);},
        removeEventListener(type,listener){if(type==="message")listeners.delete(listener);},
        postMessage(command){
          if(command==="v1|ready"||command?.scope==="wallpaper"&&command.action==="snapshot")queueMicrotask(()=>emit(state));
          if(command?.scope!=="wallpaper")return;
          window.wallpaperCommands.push(command);
          if(command.action==="download"||command.action==="apply")queueMicrotask(()=>{
            if(command.id==="cached")window.wallpaperSnapshot({displays:[{...state.displays[0],wallpaperId:"cached",state:"playing"}]});
            else window.wallpaperSnapshot({downloadQueue:[...state.downloadQueue,command.id]});
          });
          if(command.action==="cancelDownload")queueMicrotask(()=>{
            if(command.id!==state.download.id){
              window.wallpaperSnapshot({downloadQueue:state.downloadQueue.filter(id=>id!==command.id)});
              return;
            }
            const [next,...remaining]=state.downloadQueue;
            window.wallpaperSnapshot({status:"idle",download:{...state.download,status:"cancelled"}});
            if(next) window.wallpaperSnapshot({status:"busy",downloadQueue:remaining,
              download:{id:next,status:"running",received:0,total:1000,error:""}});
          });
        },
      }};
    });
    await page.goto(harness.origin);
    const back=page.getByRole("button",{name:"返回壁纸列表",exact:true});
    const primary=page.locator(".wallpaper-apply");
    const download=page.getByRole("button",{name:"下载壁纸",exact:true});
    const openCard=id=>page.locator(`.wallpaper-card[data-wallpaper-id="${id}"]`).click();
    const clickApply=async()=>{
      assert.ok(await primary.isEnabled());
      await primary.click();
      await page.getByRole("menuitem",{name:"屏幕1",exact:true}).click();
    };
    const commands=()=>page.evaluate(()=>window.wallpaperCommands.filter(command=>
      ["apply","download","cancelDownload"].includes(command.action)));
    const myWallpapers=page.getByRole("button",{name:"我的壁纸",exact:true});
    const officialWallpapers=page.getByRole("button",{name:"官方壁纸",exact:true});

    await myWallpapers.click();
    await openCard("cached");
    assert.equal(await primary.textContent(),"应用");
    await clickApply();
    await page.waitForFunction(()=>document.querySelector(".wallpaper-apply")?.textContent==="取消应用");
    assert.deepEqual(await commands(),[{version:1,scope:"wallpaper",action:"apply",id:"cached",display:"1"}]);

    await back.click();
    await officialWallpapers.click();
    await page.selectOption("#wallpaper-kind","image");
    await openCard("active");
    assert.equal(await primary.textContent(),"12%");
    assert.ok(await download.isDisabled());

    await back.click();
    await openCard("queued");
    assert.ok(await download.isEnabled());
    await download.click();
    await page.waitForFunction(()=>document.querySelector(".wallpaper-apply")?.textContent.includes("等待下载"));
    assert.ok(await download.isDisabled());
    assert.deepEqual((await commands()).at(-1),{version:1,scope:"wallpaper",action:"download",id:"queued"});

    await back.click();
    await openCard("queued-and-apply");
    assert.equal(await primary.textContent(),"下载并应用");
    await clickApply();
    await page.waitForFunction(()=>document.querySelector(".wallpaper-apply")?.textContent.includes("等待下载"));
    assert.deepEqual((await commands()).at(-1),
      {version:1,scope:"wallpaper",action:"apply",id:"queued-and-apply",display:"1"});

    await back.click();
    await myWallpapers.click();
    const transferCard=id=>page.locator(`[data-wallpaper-transfer-id="${id}"]`);
    const cancel=id=>transferCard(id).locator('button[data-wallpaper-action="cancelDownload"]');
    await transferCard("active").waitFor();
    assert.deepEqual(await page.locator("[data-wallpaper-transfer-id],.wallpaper-card[data-wallpaper-id='cached']")
      .evaluateAll(cards=>cards.map(card=>card.dataset.wallpaperTransferId||card.dataset.wallpaperId)),
    ["active","queued","queued-and-apply","cached"],"downloads appear before the saved wallpapers");
    assert.match(await transferCard("active").textContent(),/12%/);
    assert.match(await transferCard("queued").textContent(),/等待下载/);
    assert.match(await transferCard("queued-and-apply").textContent(),/等待下载/);
    await page.evaluate(()=>window.wallpaperProgress({id:"active",status:"running",received:350,total:1000,error:""}));
    assert.match(await transferCard("active").textContent(),/35%/);

    assert.ok(await cancel("queued-and-apply").isEnabled());
    await cancel("queued-and-apply").click();
    await transferCard("queued-and-apply").waitFor({state:"detached"});
    assert.deepEqual((await commands()).at(-1),{version:1,scope:"wallpaper",action:"cancelDownload",id:"queued-and-apply"});
    assert.match(await transferCard("active").textContent(),/35%/);
    assert.match(await transferCard("queued").textContent(),/等待下载/);

    await cancel("active").click();
    await transferCard("active").waitFor({state:"detached"});
    await transferCard("queued").getByText("0%",{exact:false}).waitFor();
    assert.deepEqual((await commands()).at(-1),{version:1,scope:"wallpaper",action:"cancelDownload",id:"active"});
    await page.evaluate(()=>window.wallpaperProgress({id:"queued",status:"running",received:200,total:1000,error:""}));
    assert.match(await transferCard("queued").textContent(),/20%/);

    await officialWallpapers.click();
    await openCard("queued");
    assert.equal(await primary.textContent(),"20%");
    await page.evaluate(()=>window.wallpaperProgress({id:"queued",status:"running",received:500,total:1000,error:""}));
    assert.equal(await primary.textContent(),"50%");
    assert.deepEqual(errors,[]);
  } finally {await harness.close();}
});

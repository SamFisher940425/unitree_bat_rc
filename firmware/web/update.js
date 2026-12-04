"use strict";
(() => {
  const U=window.UBRC;U.setupToken();let active=false;
  U.el("update-form").onsubmit=async event=>{
    event.preventDefault();if(active)return;const file=U.el("firmware").files[0];
    if(!file||!file.size||!U.token()){U.message("update-message","请选择非空应用bin文件并输入Token。",true);return;}active=true;U.el("upload").disabled=true;
    try {
      const info=await U.api("/api/v1/info");if(!info.ota_available)throw new Error("当前固件的升级服务尚未启用。");if(file.size>info.ota_slot_bytes)throw new Error("文件超过可用升级分区。");
      const id=U.id(),xhr=new XMLHttpRequest();xhr.open("POST","/api/v1/ota");xhr.timeout=180000;
      xhr.setRequestHeader("Authorization","Bearer "+U.token());xhr.setRequestHeader("Content-Type","application/octet-stream");xhr.setRequestHeader("X-Request-ID",id);
      xhr.upload.onprogress=p=>{if(p.lengthComputable){U.el("progress").value=p.loaded/p.total*100;U.message("update-message","上传 "+Math.round(p.loaded/p.total*100)+"%；随后设备进行完整校验。");}};
      await new Promise((resolve,reject)=>{
        xhr.onload=()=>{let body;try{body=JSON.parse(xhr.responseText);}catch(error){reject(new Error("响应不完整，结果尚未确认。"));return;}if(xhr.status===202){resolve(body);return;}const code=body.error&&body.error.code;reject(new Error(U.messages[code]||("升级被拒绝："+code)));};
        xhr.onerror=()=>reject(new Error("连接中断，升级结果尚未确认；不会自动重新上传。"));xhr.ontimeout=()=>reject(new Error("上传超时，结果尚未确认；不会自动重新上传。"));xhr.send(file);
      });
      U.el("progress").value=100;U.message("update-message","固件已校验并设为下一启动版本，设备即将重启。请稍后手动刷新。");
    }catch(error){U.message("update-message",error.message,true);active=false;U.el("upload").disabled=false;}
  };
})();

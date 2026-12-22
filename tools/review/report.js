"use strict";
(() => {
  const data = JSON.parse(document.getElementById("payload").textContent);
  const {nodes, pairs, demo, details} = data;
  const title = {upstream:"原版 SONiC", team:"团队版本", driver:"Switch Driver"};
  const lanes = Object.keys(title);
  const driver = nodes.driver.evidence;
  const tabs = ["对比总览","差异明细","功能覆盖","路由回放","采样与丢包","性能与测试","版本来源"];
  const labels = {route:"路由", neighbor:"邻居", rif:"路由接口", nexthop:"下一跳", trap:"CoPP 陷阱",
    port_qos:"端口 QoS", scheduler_uses:"调度器绑定", queue_wred:"队列 WRED", wred_uses:"WRED 绑定"};
  const statuses = {same:"一致", changed:"值不同", left:"仅左侧", right:"仅右侧", exempt:"豁免",
    ready:"可用", degraded:"降级", pending:"待确认", failed:"失败", delete_failed:"删除失败",
    removed:"已删除", unknown:"未验证", pass:"通过", fail:"失败", skip:"跳过", unsupported:"未支持",
    partial:"部分支持", implemented:"已实现", software:"软件验证", virtual:"虚拟平台验证", hardware:"真机验证"};
  const rules = ["原版默认路由","IPv6 链路本地","IPv6 多播","非物理端口接口及依赖","SAMPLEPACKET 陷阱"];
  const features = {
    routing:["IPv4 / IPv6 路由","仅默认 VRF 与端口三层接口"],
    ecmp:["ECMP","故障成员未移出时暂缓放行"],
    feedback:["逐前缀状态回报","Shadow 不写回，需独立验证"],
    audit:["转发表读回","虚拟 SAI 仅查询已知前缀"],
    copp:["CoPP","需检查附加陷阱和限速配置"],
    qos:["QoS","检查映射与绑定，队列行为待测"],
    netflow:["双向采样 · NetFlow V9","出口采样需目标平台支持"],
    drop:["丢包监控","需核对硬件事件与采集端格式"],
    vlan:["VLAN / LAG","内核网桥转发不能证明硬件下发"],
    vrf:["多 VRF","对比前需隔离默认 VRF"],
    vxlan:["VXLAN / EVPN","报文解析与隧道转发分开验收"],
    warm:["暖重启","需验证转发连续性和重放完整性"]
  };
  const esc = v => String(v ?? "").replace(/[&<>"']/g, c =>
    ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"})[c]);
  const n = v => v.toLocaleString("zh-CN", {maximumSignificantDigits:7});
  const sum = a => Object.values(a).reduce((v,x) => v+x,0);
  const differences = c => c.left+c.right+c.changed;
  const badge = k => '<span class="badge '+k+'">'+esc(statuses[k])+'</span>';
  const go = (i,t) => '<button class="link" data-tab="'+i+'">'+t+' <span aria-hidden="true">↗</span></button>';
  const note = t => '<p class="note">'+t+'</p>';
  const empty = t => '<div class="empty">'+t+'</div>';
  const box = (h,b,m="") => '<section><header><h2>'+h+'</h2>'+m+'</header>'+b+'</section>';
  const table = (head, lines) => '<div class="scroll"><table><thead><tr>'+
    head.map(h=>'<th>'+h+'</th>').join("")+'</tr></thead><tbody>'+
    lines.map(row=>'<tr>'+row.map(d=>'<td>'+d+'</td>').join("")+'</tr>').join("")+'</tbody></table></div>';
  const pairName = p => title[p.a]+' / '+title[p.b];
  const selection = (id,choices,current) => '<select id="'+id+'" aria-label="'+esc(choices[0][1])+'">'+
    choices.map(([v,t])=>'<option value="'+esc(v)+'"'+(String(v)===String(current)?' selected':'')+'>'+esc(t)+'</option>').join("")+'</select>';
  const pairOptions = () => selection("pair",pairs.map((p,i)=>[i,pairName(p)]),pairNo);
  const noPair = p => empty(({missing:"缺少一侧或两侧快照。", empty:"两侧均无可比较的表项。",
    incompatible:"场景标识不同，已停止比较。请核对拓扑、输入和故障阶段。"})[p.state]+" "+go(6,"查看输入"));
  const stamp = data.generated.replace("T"," ").replace("Z"," UTC");
  let tab = 0, pairNo = Math.max(0,pairs.findIndex(p=>p.state==="compared")), group = "", status = "";
  let tick=0, minPaths=1, timer=null;
  const root=document.getElementById("app");
  const synthetic = demo && !driver.routes.length;
  const events = synthetic ? ["ready","degraded","pending","ready"].map((phase,i)=>({
    phase, active:[2,1,0,2][i], requested:2, prefix:"示例路由", sequence:i+1,
    reason:["两条路径均可用","仅保留有效成员","所有下一跳均失效","两个邻居均已恢复"][i]
  })) : driver.routes;

  function context(p) {
    if (demo) return note("两侧表项均为模拟快照。驱动侧故意将一条 ECMP 改为单路径。豁免项单列，不计入一致项。");
    if (nodes[p.a].scenario==="isolated-e2e" && p.scenario_match)
      return note("原版使用预设 ASIC_DB 快照，驱动侧来自隔离环境中的虚拟 SAI Shadow 运行。豁免项不计入一致项。");
    if (p.state !== "compared") return "";
    return note((p.scenario_match?"场景标识相同。":"缺少场景标识，请核对输入和采集时刻。")+
      (p.aggregate_wred?"部分队列缺少名称，WRED 按使用次数比较。":"")+"表项一致只能证明比较范围内的状态相同。");
  }

  function totals(p) {
    if(p.state!=="compared") return noPair(p);
    const c=p.counts,total=sum(c),d=differences(c);
    const start=100*c.same/total, end=100*(total-c.exempt)/total;
    const verdict=d? "有 "+n(d)+" 项差异需要核查" : c.same ? "未发现未豁免的差异" : "所有差异均已豁免";
    const values=[[c.same,"一致","green"],[d,"待核查","orange"],[c.exempt,"已豁免","muted"]];
    return '<div class="hero"><div class="ring" style="--green:'+start+'%;--orange:'+end+'%">'+
      '<div><b>'+n(total)+'</b><small>对比项</small></div></div><div class="heroText"><div class="kicker">'+
      esc(pairName(p))+'</div><h2>'+verdict+'</h2><div class="numbers">'+values.map(([v,t,k])=>
        '<div><span><i class="'+k+'"></i>'+t+'</span><strong>'+n(v)+'</strong></div>').join("")+
        '</div></div></div>'+context(p);
  }

  function chart(p) {
    if(p.state!=="compared") return "";
    const rows=Object.entries(p.groups).sort((a,b)=>sum(b[1])-sum(a[1]));
    const max=sum(rows[0][1]);
    return box("按对象查看",'<div class="chart">'+rows.map(([k,c])=>{
      const blocks=[[c.same,"green","一致"],[differences(c),"orange","待核查"],[c.exempt,"muted","已豁免"]];
      const tip=blocks.map(([v,,t])=>t+" "+n(v)).join(" · ");
      return '<button data-group="'+k+'" title="'+tip+'" aria-label="'+labels[k]+' '+tip+'"><span>'+labels[k]+
        '</span><div class="track">'+blocks.map(([v,color])=>'<i style="width:'+100*v/max+'%" class="'+color+'"></i>').join("")+
        '</div><b>'+n(sum(c))+'</b><span class="chevron">›</span></button>';
    }).join("")+'</div>',go(1,"查看差异"));
  }

  function sources() {
    return box("版本来源",lanes.map((k,i)=>{
      const lane=nodes[k], ev=lane.evidence;
      const name=ev.version || lane.commit.slice(0,12) || (demo && lane.snapshot?"模拟快照":lane.snapshot?"版本未知":"未导入");
      const sai=lane.header_sai?"SAI "+esc(lane.header_sai)+" · 头文件":lane.declared_sai?"SAI "+esc(lane.declared_sai)+" · 待核验":"";
      return '<div class="source"><span class="letter '+(lane.snapshot?"loaded":"")+'">'+("ABC"[i])+'</span>'+
        '<div><b>'+title[k]+'</b><small>'+esc(name)+(sai?"<br>"+sai:"")+'</small></div>'+
        '<span>'+(lane.snapshot?n(lane.fact_count)+" 项":"—")+'</span></div>';
    }).join(""),go(6,"详情"));
  }

  function evidenceCard() {
    const rows=[["测试记录",driver.tests.length,5],["路由状态",driver.routes.length,3],["遥测验证",driver.telemetry.length,4]];
    const fails=[...driver.tests,...driver.telemetry].filter(x=>x.status==="fail").length;
    return box("驱动验证记录", '<div class="shortcuts">'+rows.map(([t,v,i])=>
      '<button data-tab="'+i+'"><span>'+t+'</span><b>'+(v?n(v):"—")+'</b></button>').join("")+'</div>'+
      note((fails?'有 '+fails+' 条失败记录。':'')+esc(driver.environment || "没有提供验证环境。")+
        (demo && (driver.tests.length || driver.telemetry.length || Object.keys(driver.metrics).length)?"。测试、性能和 UDP 收包记录单独导入，与左侧模拟快照无关。":"")),
      go(5,"测试结果"));
  }

  function overview(p){
    return '<div class="layout"><div>'+totals(p)+chart(p)+'</div><aside>'+sources()+evidenceCard()+
      box("转发路径",'<div class="paths"><b>原版 SONiC</b><p>orchagent → ASIC_DB → syncd → SAI</p>'+
      '<b>Switch Driver</b><p>FwdCore → HwSwitch → SAI</p></div>'+note("Shadow 旁路计算。Replace 接管转发后需另测流量和收敛。"))+
      '</aside></div>';
  }

  function detail(p) {
    if (p.state!=="compared") return noPair(p);
    const choices=[["","全部对象"], ...Object.keys(p.groups).map(k=>[k,labels[k]])];
    const filters=selection("group",choices,group)+selection("status",[["","全部差异"],...["changed","left","right","exempt"].map(k=>[k,statuses[k]])],status);
    const columns=["same","left","right","changed","exempt"];
    const rows=Object.entries(p.groups).filter(([k])=>!group || group===k)
      .map(([k,c])=>[labels[k],...columns.map(col=>c[col]&&col!=="same"&&col!=="exempt"?"<b class='accent'>"+n(c[col])+"</b>":n(c[col]))]);
    const shown=p.items.filter(r=>(!group || group===r.kind)&&(!status || r.status===status));
    const count=Object.entries(p.groups).filter(([k])=>!group || group===k).reduce((a,[k,c])=>a+(status?c[status]:differences(c)+c.exempt),0);
    const cell=v=>v===null?"—":v===""?"存在":"<code>"+esc(v)+"</code>";
    const content=shown.length?table(["对象",title[p.a],title[p.b],"分类"],
      shown.map(r=>[esc(r.key),cell(r.left),cell(r.right),badge(r.status)+(r.rule===null?"":"<small>"+rules[r.rule]+"</small>")])):
      empty(count===0?"此筛选下没有差异。":p.items.length?"筛选结果不在前 500 个样本中。":"默认隐藏键和值。在内网加入 <code>--include-details</code> 重新生成，可查看明细。");
    return context(p)+box("对象统计",table(["对象",...columns.map(k=>statuses[k])],rows),'<div class="filters">'+filters+'</div>')+
      box("差异样本",content,'<small>展示 '+n(shown.length)+' / '+n(count)+' 项</small>')+
      box("比较范围",note((p.b==="driver"?"驱动对比沿用默认豁免项，包括"+rules.join("、")+"。":"两份 SONiC 快照之间不应用驱动豁免。")+
      "仅比较单交换机默认 VRF。转发结果、采样报文、丢包事件和芯片行为需单独验证。"));
  }

  function coverage() {
    return box("功能验收矩阵", table(["功能",...lanes.map(k=>title[k]),"驱动验证边界"],Object.entries(features).map(([id,[t,note]])=>{
      return [t,...lanes.map(k=>{
        const item=nodes[k].evidence.features[id];
        if(!item)return badge("unknown");
        return badge(item.stage)+(item.owner||item.ticket?'<small>'+esc([item.owner,item.ticket].filter(Boolean).join(" · "))+'</small>':"");
      }),note];
    }))+note("各版本的状态取自 evidence.features。缺失的证据标记为未验证。可从内网导入阶段、负责人和工单标识，见版本来源。"));
  }

  function replay() {
    if(!events.length)return empty("缺少逐前缀回报。请从隔离的 normal 或 replace 测试导入 routes。");
    const active=events[tick];
    const canDecide=["ready","degraded"].includes(active.phase);
    const advice=active.phase==="unknown"?"需确认":active.phase==="removed"?"已删除":
      canDecide && active.active>=minPaths?"满足路径门槛":"暂缓放行";
    const controls='<div class="filters"><button class="plain" id="play">'+(timer?"暂停":"播放")+'</button>'+
      '<button class="plain" id="next">下一步</button></div>';
    const cells=events.map((e,i)=>'<button data-tick="'+i+'" class="'+(tick===i?"picked":"")+'" aria-pressed="'+(tick===i)+'"><small>序号 '+
      e.sequence+'</small>'+badge(e.phase)+'<b>'+e.active+' / '+e.requested+'</b></button>').join("");
    return box(synthetic?"ECMP 故障演示 · 模拟":"路由状态回放",'<div class="timeline">'+cells+'</div>'+
      '<div class="decision"><div><small>当前路由</small><b>'+esc(active.prefix)+'</b></div><div><small>有效 / 请求路径</small><b>'+active.active+' / '+active.requested+
      '</b></div><div><small>最少路径</small>'+selection("min",[[1,"1 条"],[2,"2 条"],[3,"3 条"],[4,"4 条"]],minPaths)+
      '</div><div><small>回放建议</small><b>'+advice+'</b></div></div>'+
      note((active.reason?esc(active.reason)+"。":"")+"建议仅按回报阶段和路径数计算，不校验租约及读回差异，不会操作 FRR。"),controls)+
      box("如何判定降级",note("仅当失效成员已移出组、留下的成员均可用时，degraded 才能按最少路径数放行。失效成员仍在转发表时，pending 会阻止放行。"));
  }

  function telemetry() {
    const rows=lanes.flatMap(k=>nodes[k].evidence.telemetry.map(t=>[title[k],esc(t.type),esc(t.description),n(t.count),badge(t.status)]));
    return box("采集端证据",rows.length?table(["来源","数据类型","场景","数量","验证"],rows):empty("尚未提供采集端证据。"))+
      '<div class="two">'+box("流采样 · NetFlow V9",note("分别验证 IPv4 与 IPv6、入向与出向、采样率、模板及管理接口。检查采集器收到的报文。"))+
      box("丢包监控 · UDP / JSON",note("区分 FIB miss、缓存耗尽和 ACL 拒绝，检查外层与内层字段。回放不能证明 ASIC 产生了事件。"))+'</div>';
  }

  function results() {
    const byId=new Map();
    for(const k of lanes) for(const [key,m] of Object.entries(nodes[k].evidence.metrics)){
      const id=JSON.stringify([key,m.unit]);
      if(!byId.has(id))byId.set(id,{name:m.label,unit:m.unit});
      byId.get(id)[k]=m.value;
    }
    const stats=[...byId.values()].map(m=>[esc(m.name),...lanes.map(k=>m[k]==null?"—":n(m[k])),esc(m.unit)]);
    const tests=lanes.flatMap(k=>nodes[k].evidence.tests.map(t=>[title[k],esc(t.name),badge(t.status),esc(t.detail||"—")]));
    return box("性能与资源", (stats.length?table(["指标",...lanes.map(k=>title[k]),"单位"],stats):empty("没有导入性能数据。"))+
      note("只在相同硬件、负载、时长和测试方法下比较性能。空白项表示尚未测量。"))+
      box("测试记录",tests.length?table(["来源","用例","结果","说明"],tests):empty("尚未导入测试结果。"));
  }

  function versions() {
    const attrs=[["代码提交",x=>x.commit],["版本",x=>x.evidence.version],["场景",x=>x.scenario],["环境",x=>x.evidence.environment],
      ["基线导出时间",x=>x.captured],["取证时间",x=>x.evidence.captured],["声明的 SAI（待核验）",x=>x.declared_sai],
      ["SAI 头文件",x=>x.header_sai],...["sonic-swss","sonic-swss-common","sonic-sairedis","SAI","sonic-frr"].map(k=>[k,x=>x.components[k]])];
    return box("版本和依赖",table(["来源",...lanes.map(k=>title[k])],attrs.map(([k,f])=>[k,...lanes.map(l=>esc(f(nodes[l])||"—"))])))+
      box("内网接入流程",'<ol><li>在内网使用 <code>tools/review/baseline.py</code> 导出团队基线。仅提供版本号时，功能进度仍为未验证。</li>'+
      '<li>使用同一拓扑、输入和故障阶段，分别保存原版、团队版的 ASIC_DB 与驱动的 <code>--dump-json</code> 快照。</li>'+
      '<li>用 <code>tools/review/report.py</code> 在本地重新生成报告。默认仅公开汇总和明确提供的元数据，请复核后再分享。</li></ol>'+
      note("导入参数、字段格式和验证边界见 docs/comparison.md。报告离线运行，不会访问 GitLab 或 Redis。"));
  }

  function draw() {
    const p=pairs[pairNo];
    root.innerHTML='<div class="top"><div><div class="brand"><svg viewBox="0 0 32 32" fill="none" aria-hidden="true">'+
      '<path fill="#11cbb8" d="M1 7 16 0l15 7-15 7z"/><path stroke="#86e8d4" stroke-width="3" d="m2 15 14 7 14-7M2 23l14 7 14-7"/>'+
      '</svg>Switch Driver</div><div class="actions"><span>'+(details?"私有明细":demo?"模拟对比":"离线报告")+'</span>'+
      '<button id="export">导出 JSON ↓</button></div></div></div><main><div class="intro"><div><h1>SONiC 转发对比</h1>'+
      '<small>生成于 '+stamp+'</small></div>'+(tab<2?pairOptions():"")+'</div>'+
      '<nav aria-label="报告章节">'+tabs.map((t,i)=>'<button data-tab="'+i+'" '+(i===tab?'aria-current="page"':'')+'>'+t+'</button>').join("")+
      '</nav><div class="body">'+[overview,detail,coverage,replay,telemetry,results,versions][tab](p)+'</div>'+
      '<footer>Switch Driver　/　离线验证报告<span>'+esc(data.format)+'</span></footer></main>';
    const selected=root.querySelector(".picked");
    if(selected)selected.parentElement.scrollLeft=Math.max(0,selected.offsetLeft-selected.parentElement.offsetLeft-15);
    const current=root.querySelector("[aria-current]");
    current.parentElement.scrollLeft=Math.max(0,current.offsetLeft-current.parentElement.offsetLeft-10);
  }

  function pause(){clearInterval(timer);timer=null}
  function advance(){
    if(tick<events.length-1)tick++;
    if(tick===events.length-1)pause();
    draw();
  }
  root.addEventListener("click",event=>{
    const b=event.target.closest("button");
    if(!b)return;
    if(b.id==="export"){
      const url=URL.createObjectURL(new Blob([JSON.stringify(data,null,2)],{type:"application/json"}));
      const a=document.createElement("a");
      a.href=url; a.download="report.json"; a.click();
      setTimeout(()=>URL.revokeObjectURL(url),2000);
      return;
    }
    const playing=!!timer;
    pause();
    if(b.dataset.tab!==undefined||b.dataset.group){
      tab=b.dataset.group?1:+b.dataset.tab; group=b.dataset.group||""; status="";
      window.scrollTo(0,0);
    }else if(b.dataset.tick!==undefined)tick=+b.dataset.tick;
    else if(b.id==="next")tick=(tick+1)%events.length;
    else if(b.id==="play"&&!playing){
      if(tick===events.length-1)tick=0;
      timer=setInterval(advance,1600);
    }
    draw();
  });
  root.addEventListener("change",event=>{
    const s=event.target;
    if(s.id==="pair"){pairNo=+s.value;group="";status="";}
    if(s.id==="group")group=s.value;
    if(s.id==="status")status=s.value;
    if(s.id==="min")minPaths=+s.value;
    draw();
  });
  draw();
})();

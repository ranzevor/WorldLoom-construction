import {port,mounted} from "/play/sdk/v1/ports.js";
export function mountSpatial(bindings) {
  port("viewport").innerHTML = `
<svg class="symbols" aria-hidden="true" xmlns="http://www.w3.org/2000/svg">
    <symbol id="i-bag" viewBox="0 0 24 24"><path d="M9 6V4a3 2 0 0 1 6 0v2M8 6h8a4 4 0 0 1 4 4v10a1.5 1.5 0 0 1-1.5 1.5h-13A1.5 1.5 0 0 1 4 20V10a4 4 0 0 1 4-4ZM8 18v-4h8v4M10 10h4"/></symbol>
</svg>
    <canvas id="stage-canvas" tabindex="0"></canvas>

  <div id="play-hint" class="play-hint hidden"></div>

  <div id="boss-bar">
    <div class="boss-title-row">
      <span id="boss-name">-</span>
      <span id="boss-hp-text">0 / 0</span>
    </div>
    <div class="boss-track">
      <div id="boss-hp-fill" class="boss-fill" style="width:0%"></div>
    </div>
  </div>

  <aside id="hud-left">
    <div class="hud-vitals-card">
      <div class="hud-world-row">
        <span id="hud-world-title" class="world-title-text"></span>
        <span id="hud-clock-chip" class="clock-chip">☀ 06:00</span>
      </div>
      <div id="hud-bars" class="hud-bars-col"></div>
      <div id="hud-badges" class="hud-stat-row"></div>
    </div>
  </aside>

  <aside id="debug-overlay" class="debug-overlay" aria-hidden="true">
    <div class="debug-head">诊断视图</div>
    <div id="debug-lines" class="debug-lines"></div>
  </aside>

  <section id="chat-box" class="chat-idle">
    <div id="chat-log"></div>
    <form id="chat-form">
      <input id="chat-input" type="text" placeholder="按 Enter 发送聊天..." autocomplete="off" />
    </form>
  </section>

  <div id="hotbar-wrap">
    <div id="hotbar-item-label" class="hotbar-item-label"></div>
    <nav id="hotbar" aria-label="Hotbar"></nav>
  </div>

`;
  port("overlays").innerHTML = `
  <div id="death-overlay" class="overlay">
    <div class="modal-card narrow">
      <div class="modal-head">
        <strong style="color:#fca5a5">角色已倒下</strong>
      </div>
      <div class="modal-body form-col">
        <p class="muted">发起重生请求后，服务端确认将把角色恢复至绑定重生点。</p>
        <button id="btn-respawn" class="primary big-btn">重新出发 [R]</button>
      </div>
    </div>
  </div>

  <div id="action-modal" class="overlay" role="dialog" aria-labelledby="modal-title">
    <div class="modal-card">
      <div class="modal-head">
        <strong id="modal-title">背包与世界交互</strong>
        <button id="btn-close-modal" class="small">返回游戏 [Esc]</button>
      </div>
      <div class="modal-tabs" id="modal-tabs"></div>
      <div class="modal-body" id="modal-body"></div>
    </div>
  </div>
`;
  port("controls").innerHTML = `
<button id="btn-open-modal" class="icon-pill" title="背包与制作" aria-label="背包与制作"><svg class="icon" aria-hidden="true"><use href="#i-bag"/></svg><span>背包</span></button>
`;
  port("tools").innerHTML = `
<button id="btn-menu-inv">背包 <kbd data-binding="inventory"></kbd></button>
<button id="btn-menu-craft">制作 <kbd data-binding="craft"></kbd></button>
<button id="btn-menu-shop">交易 <kbd data-binding="shop"></kbd></button>
<button id="btn-menu-f3">诊断信息 <kbd data-binding="diagnostics"></kbd></button>
`;
  for (const label of port("tools").querySelectorAll("[data-binding]"))
    label.textContent=String(bindings[label.dataset.binding]||"").replace(/^Key/,"");
  port("agentBefore").innerHTML = `
<button id="btn-agent-join" class="primary" hidden>邀请 AI 队友</button>
`;
  port("agentInfo").innerHTML = `
<div class="agent-escort" id="agent-escort" hidden>
  <span id="agent-distance" title="与队友的水平距离"></span>
  <button id="btn-agent-follow" type="button" aria-pressed="false">跟随我</button>
</div>
<details hidden id="agent-follow-settings">
  <summary>跟随设置</summary>
  <fieldset id="agent-follow-options">
    <label>保持距离<input id="agent-follow-radius" type="number" required value="2" min="0.1" max="4" step="0.1"></label>
    <label>间隔（秒）<input id="agent-follow-interval" type="number" required value="0.5" min="0.1" max="3600" step="0.1"></label>
    <label>最多轮数<input id="agent-follow-limit" type="number" required value="256" min="1" max="1024" step="1"></label>
  </fieldset>
</details>
<details id="agent-inventory">
  <summary id="agent-items-title">随身物品</summary>
  <ul id="agent-items"></ul>
</details>
`;
  port("agentActions").innerHTML = `
<div class="agent-quick" id="agent-quick" aria-label="快捷指令" hidden>
  <button data-task="approach" type="button">靠近我</button>
  <button data-task="left" type="button">向左走</button>
  <button data-task="right" type="button">向右走</button>
  <button data-task="forward" type="button">向前走</button>
  <button data-task="back" type="button">向后走</button>
  <button data-task="stop" type="button">停下</button>
</div>
<section id="agent-spatial-tools" hidden>
  <details id="agent-navigation">
    <summary>规划路线</summary>
    <fieldset id="agent-route-form">
      <label>目的地<select id="agent-goal-type">
        <option value="position">指定坐标</option>
        <option value="cell">按地块条件寻找</option>
      </select></label>
      <div id="agent-cell-query" hidden>
        <div class="agent-coordinates">
          <label>观察距离<input id="agent-cell-distance" type="number" value="12" min="1" max="24" step="1"></label>
          <label>地块特性<select id="agent-cell-kind">
            <option value="">全部可见地块</option>
            <option value="produces">有产出</option><option value="interactive">可交互</option>
            <option value="solid">实体</option><option value="climbable">可攀爬</option>
            <option value="fluid">液体</option><option value="hazardous">有危险</option>
          </select></label>
        </div>
        <div class="agent-coordinates">
          <label>地块标识<input id="agent-cell-key" autocomplete="off" placeholder="不限"></label>
          <label>产出物编号<input id="agent-cell-product" type="number" min="1" max="65535" step="1" placeholder="不限"></label>
        </div>
        <label class="agent-inline"><input id="agent-cell-usable" type="checkbox">只选当前工具可处理且无危险的地块</label>
        <button type="button" id="agent-survey">观察附近</button>
        <label>范围内的目标<select id="agent-cell-choice"><option value="">沿可达路线选择</option></select></label>
        <small id="agent-cell-count" role="status"></small>
      </div>
      <div class="agent-coordinates" id="agent-position-query">
        <label>X<input id="agent-goal-x" type="number" step="any" required></label>
        <label>Y<input id="agent-goal-y" type="number" step="any" required></label>
        <label>Z<input id="agent-goal-z" type="number" step="any"></label>
      </div>
      <div class="agent-coordinates">
        <label>到达半径<input id="agent-goal-radius" type="number" min="0.01" max="4" step="any" value="0.8" required></label>
        <label>最多步数<input id="agent-route-depth" type="number" min="1" max="32" value="16" required></label>
      </div>
      <details>
        <summary>按实际结果完成</summary>
        <label>完成条件<select id="agent-outcome"></select></label>
        <label id="agent-outcome-item" hidden>物品编号<input id="agent-outcome-item-id" type="number" min="1" max="65535" step="1"></label>
        <div class="agent-coordinates" id="agent-outcome-args" hidden>
          <label>比较<select id="agent-outcome-op">
            <option value="gte">至少</option><option value="lte">至多</option>
            <option value="eq">等于</option><option value="ne">不同于</option>
            <option value="gt">大于</option><option value="lt">小于</option>
          </select></label>
          <label>目标值<input id="agent-outcome-value" type="number" step="any" value="1"></label>
        </div>
        <small id="agent-outcome-now"></small>
        <p>指标已满足会直接结束。持续委托每轮重新观察，未达成时可再次执行到达行动。</p>
      </details>
      <label class="agent-inline" id="agent-arrival-row"><input type="checkbox" id="agent-arrival">抵达后执行下方所选作品行动</label>
      <button type="button" id="agent-plan-route">规划行动</button>
      <div id="agent-travel" aria-live="polite"></div>
    </fieldset>
  </details>
  <details id="agent-package-action">
    <summary>作品行动</summary>
    <fieldset id="agent-action-form">
      <label>开放的行为<select id="agent-operation"></select></label>
      <p id="agent-operation-info"></p>
      <label>目标编号（可选）<input id="agent-target-id" inputmode="numeric"></label>
      <label>具体操作<select id="agent-command-name"></select></label>
      <div id="agent-command-parameters"></div>
      <p id="agent-command-source"></p>
      <label id="agent-operation-json">行动参数 JSON<textarea id="agent-operation-payload" rows="3" spellcheck="false"></textarea></label>
      <details><summary>行为契约</summary><pre id="agent-command-contract"></pre></details>
      <button type="button" id="agent-perform">执行行动</button>
    </fieldset>
  </details>
</section>
`;

  return {
    canvas: mounted("stage-canvas"),
    playHint: mounted("play-hint"),
    bossBar: mounted("boss-bar"),
    bossName: mounted("boss-name"),
    bossHpText: mounted("boss-hp-text"),
    bossHpFill: mounted("boss-hp-fill"),
    hudWorldTitle: mounted("hud-world-title"),
    hudClockChip: mounted("hud-clock-chip"),
    hudBars: mounted("hud-bars"),
    hudBadges: mounted("hud-badges"),
    hotbarItemLabel: mounted("hotbar-item-label"),
    hotbar: mounted("hotbar"),
    debugOverlay: mounted("debug-overlay"),
    debugLines: mounted("debug-lines"),
    chatBox: mounted("chat-box"),
    chatLog: mounted("chat-log"),
    chatForm: mounted("chat-form"),
    chatInput: mounted("chat-input"),
    btnMenuInv: mounted("btn-menu-inv"),
    btnMenuCraft: mounted("btn-menu-craft"),
    btnMenuShop: mounted("btn-menu-shop"),
    btnMenuF3: mounted("btn-menu-f3"),
    btnOpenModal: mounted("btn-open-modal"),
    deathOverlay: mounted("death-overlay"),
    btnRespawn: mounted("btn-respawn"),
    actionModal: mounted("action-modal"),
    modalTabs: mounted("modal-tabs"),
    modalBody: mounted("modal-body"),
    btnCloseModal: mounted("btn-close-modal"),
  };
}

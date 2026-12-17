// Match details panel (ui/details.js): rules + Judgement and each fighter's build on the match page.
//   A  without a disc: the panel is there (collapsed), opens, shows the Judgement, the changed rules, one card per fighter with level / stats / ids, a popup on hover, no page errors
//   B  with ISO=/path/to/Dissidia-012.iso (read in the page, nothing kept): the item names, their stats and help text and the icons come from the disc
//   node tests/s22_details.mjs [ISO=...]
import { start, page, shot } from './lib.mjs';
const ISO = process.env.ISO;
const env = await start();
let fail = 0; const ok = (c, m, extra = '') => { if (!c) { fail++; console.log('FAIL', m, extra); } else console.log('ok', m); };
try {
  const p = await page(env, { w: 1280, h: 900 });
  await p.goto(env.url + '#/match/h90'); await p.waitForSelector('.md');
  ok(await p.$eval('.md', (e) => e.classList.contains('collapsed')), 'A panel starts collapsed (under the match log)');
  await p.click('.md .lg-toggle'); await p.waitForSelector('.md-f');
  const a = await p.evaluate(() => ({ judge: document.querySelector('.md-rules .md-line b').textContent, cards: document.querySelectorAll('.md-f').length, nf: window.__spectator.view.match.fighters.length,
    lv: document.querySelector('.md-lv b').textContent, stats: [...document.querySelectorAll('.md-f')[0].querySelectorAll('.md-stat b')].map((b) => b.textContent),
    items: [...document.querySelectorAll('.md-f')[0].querySelectorAll('.md-item .md-nm')].map((e) => e.textContent), note: document.querySelector('.md-note')?.textContent || '' }));
  ok(['None', 'Cosmos', 'Chaos', 'Double', 'Random'].includes(a.judge), 'A Judgement shown: ' + a.judge);
  ok(a.cards === a.nf, `A one build card per fighter (${a.cards}/${a.nf})`);
  ok(+a.lv >= 1 && a.stats.length === 4 && a.stats.every((s) => /^[\d,]+$/.test(s)), `A level ${a.lv} and HP / BRV / ATK / DEF ${a.stats.join(' ')}`);
  ok(a.items.some((t) => /#\d+/.test(t)), 'A without a disc the items show their ids: ' + a.items.slice(0, 3).join(', '));
  ok(await p.$$eval('.md-job', (e) => e.length) >= 2, 'A job rows shown (job + the team\'s advanced jobs)');
  ok(/Load your disc/.test(a.note), 'A the panel says the names come from the disc');
  await p.hover('.md-f .md-item:not(.empty)'); await p.waitForSelector('.md-tip:not([hidden])');
  ok(/Load your disc/.test(await p.$eval('.md-tip', (e) => e.textContent)), 'A hover popup (no disc)');
  await p.$eval('.md', (e) => e.scrollIntoView()); await shot(p, 's22_details_nodisc');
  if (ISO) {
    await p.evaluate(() => { document.body.insertAdjacentHTML('beforeend', '<input type="file" id="__iso" style="position:fixed;left:0;bottom:0;width:1px;height:1px;opacity:0">'); });
    await p.setInputFiles('#__iso', ISO);
    await p.evaluate(async () => { await window.__spectator.useIsoFile(document.getElementById('__iso').files[0]); });
    await p.waitForFunction(() => [...document.querySelectorAll('.md-eq .md-nm')].some((e) => !/#\d+/.test(e.textContent)) && ![...document.querySelectorAll('.md-job .md-nm')].some((e) => /^Job \d/.test(e.textContent)), null, { timeout: 60000 });
    const b = await p.evaluate(() => ({ names: [...document.querySelectorAll('.md-nm')].map((e) => e.textContent), icons: document.querySelectorAll('img.md-ic').length, small: [...document.querySelectorAll('.md-item small')].map((e) => e.textContent),
      summons: [...document.querySelectorAll('.md-f .md-line b')].map((e) => e.textContent) }));
    ok(b.names.includes('Lionheart') || b.names.includes('Ragnarok'), 'B names from the disc: ' + [...new Set(b.names)].slice(0, 6).join(', '));
    ok(b.icons >= 4, `B icons from the disc (${b.icons})`);
    ok(b.small.some((s) => /^ATK \+\d+$/.test(s)), 'B weapon stat from the item table: ' + b.small.find((s) => s.startsWith('ATK')));
    const jobs = await p.$$eval('.md-job .md-nm', (els) => els.map((e) => e.textContent));
    ok(jobs.length >= 2 && jobs.every((j) => /^(Freelancer|Warrior|Monk|Thief|Dark Knight|Dragoon|White Mage|Black Mage|Summoner|Mime|Knight|Samurai|Berserker|Mystic Knight|Ninja|Sage)$/.test(j)), 'B job names from the disc: ' + jobs.join(', '));
    await p.hover('.md-job .md-item'); await p.waitForSelector('.md-tip:not([hidden])');
    ok(/Job/.test(await p.$eval('.md-tip', (e) => e.innerText)) && (await p.$eval('.md-tip', (e) => e.children.length)) >= 3, 'B job popup has the bonus: ' + (await p.$eval('.md-tip', (e) => e.innerText)).replace(/\n/g, ' | '));
    ok(b.summons.some((s) => /Carbuncle|Asura|Ifrit/.test(s)), 'B summonstone names: ' + b.summons.filter((s) => /AUTO|Asura|Ifrit|Carbuncle/.test(s)).join(', '));
    const w = await p.$$eval('.md-item', (els) => els.findIndex((e) => /Lionheart|Ragnarok/.test(e.textContent)));
    await p.hover(`.md-item >> nth=${w}`); await p.waitForSelector('.md-tip:not([hidden])');
    const tip = await p.$eval('.md-tip', (e) => e.innerText);
    ok(/ATK \+68/.test(tip) && /\w+ \+\d+%/.test(tip), 'B popup has the stat and the effect: ' + tip.replace(/\n/g, ' | '));
    await shot(p, 's22_details_disc');
  } else console.log('(B skipped: set ISO=/path/to/Dissidia-012.iso)');
  ok(!p.errs.length, 'no page errors', p.errs.join(' | '));
} finally { await env.stop(); }
console.log(fail ? `${fail} FAILED` : 'ALL OK'); process.exit(fail ? 1 : 0);

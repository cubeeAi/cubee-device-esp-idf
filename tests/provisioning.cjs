// SPDX-License-Identifier: Apache-2.0
// 使用两个相互隔离的浏览器会话模拟两台手机。所有 HTTP 都由内存中的配网服务响应。
const assert = require('node:assert/strict');
const fs = require('node:fs');
const { chromium } = require('playwright');
const html = fs.readFileSync(process.argv[2] || 'components/cubee_provisioning/cubee_setup.html');
const url = 'http://192.168.4.1/';

async function run(browser) {
    const phones = await Promise.all([320, 390].map(width =>
        browser.newPage({ viewport: { width, height: 810 } })));
    let state = 'idle', owner = '', posts = 0, loseResponse = false;
    const errors = [];
    for (const phone of phones) {
        phone.setDefaultTimeout(5000);
        phone.on('pageerror', error => errors.push(error.message));
        await phone.route('**/*', async route => {
            const req = route.request();
            const path = new URL(req.url()).pathname;
            const id = req.headers()['x-cubee-trial'] || '';
            if (path === '/') return route.fulfill({ contentType: 'text/html;charset=utf-8', body: html });
            if (path === '/scan') return route.fulfill({ json: [
                { ssid: '测试网络', secured: false, signalLevel: 5 }
            ] });
            if (path === '/wifi/status') {
                const foreign = owner && id !== owner;
                const body = foreign ? (state === 'saved' ? 'other_saved' :
                    state === 'connecting' ? 'other_busy' : 'idle') : state;
                return route.fulfill({ body });
            }
            assert.equal(path, '/save');
            assert.equal(req.method(), 'POST');
            assert.equal(req.headers()['x-cubee-provision'], '1');
            ++posts;
            if (state === 'connecting' || state === 'saved') {
                return route.fulfill({ status: 409, body: 'busy' });
            }
            owner = id;
            state = 'connecting';
            if (loseResponse) return route.abort();
            return route.fulfill({ body: state });
        });
        await phone.goto(url);
        await phone.click('.network');
    }
    const [a, b] = phones;
    // B 已打开页面，A 在 B 提交前保存完成。B 必须说明本次未提交，不能接收 A 的成功。
    await a.click('#save');
    await a.waitForFunction(() => document.getElementById('save').disabled);
    state = 'saved';
    await a.waitForFunction(() => document.getElementById('save').textContent === '已保存');
    await b.click('#save');
    await b.waitForFunction(() => document.getElementById('save').textContent !== '正在试连…');
    assert.notEqual(await b.innerText('#save'), '已保存');
    assert.match(await b.innerText('#message'), /未提交/);
    assert.match(owner, /^[0-9a-f]{32}$/);
    assert.equal(posts, 2);
    await a.reload();
    await a.waitForFunction(() => document.getElementById('save').textContent === '已保存');
    await b.reload();
    await b.waitForFunction(() => document.getElementById('message').textContent.includes('其他'));
    assert.notEqual(await b.innerText('#save'), '已保存');

    // POST 响应丢失时只能查询本次结果。另一手机随后成功，原手机不能显示误报。
    state = 'idle';
    owner = '';
    loseResponse = true;
    await a.reload();
    await a.click('.network');
    await a.click('#save');
    await a.waitForFunction(() => document.getElementById('save').disabled);
    const firstId = owner;
    state = 'failed';
    await a.waitForFunction(() => document.getElementById('message').textContent.includes('连接失败'));
    await a.click('#save');
    await a.waitForFunction(() => document.getElementById('save').disabled);
    assert.notEqual(owner, firstId);
    owner = '1'.repeat(32);
    state = 'saved';
    await a.waitForFunction(() => document.getElementById('message').textContent.includes('其他'));
    assert.notEqual(await a.innerText('#save'), '已保存');
    assert.equal(posts, 4);
    assert.deepEqual(errors, []);
    console.log('PASS: two phones, HTTP 409, refresh, lost response, retry and trial ownership');
}

(async () => {
    const browser = await chromium.launch({ executablePath: process.env.CUBEE_CHROMIUM });
    try { await run(browser); } finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });

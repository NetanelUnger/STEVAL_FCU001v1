'use strict';
// The local server serves the panel and authenticates OTA updates only.
const http = require('node:http');
const fs = require('node:fs');
const path = require('node:path');
const files = new Map([
  ['/','text/html'], ['/index.html','text/html'], ['/panel.css','text/css'],
  ['/protocol.js','text/javascript'], ['/board.svg','image/svg+xml'], ['/app.js','text/javascript'],
  ['/bench.js','text/javascript'], ['/bench.css','text/css'],
  ['/remote.js','text/javascript'], ['/remote.css','text/css'],
  ['/wiki.js','text/javascript'], ['/wiki.css','text/css'],
  ['/update.js','text/javascript'], ['/update.css','text/css']
]);
const host = '127.0.0.1';
const port = 8787;
const address = 'http://' + host + ':' + port + '/';
const server = http.createServer((req,res) => {
  const route = req.url.split('?')[0];
  if(route==='/ota/package' || route==='/ota/gate')
    return require('./update.cjs').serve(req,res,route,[host+':'+port,'localhost:'+port]);
  if (!['GET','HEAD'].includes(req.method) || !files.has(route) ||
      ![host+':'+port, 'localhost:'+port].includes(req.headers.host)) {
    res.writeHead(404).end(); return;
  }
  const name = route === '/' ? 'index.html' : route.slice(1);
  fs.readFile(path.join(__dirname,'dist',name), (error, body) => {
    if (error) { res.writeHead(404).end(); return; }
    res.writeHead(200,{'Content-Type':files.get(route)+'; charset=utf-8',
      'Cache-Control':'no-store', 'X-Content-Type-Options':'nosniff', 'X-Frame-Options':'DENY',
      'Permissions-Policy':'bluetooth=(self)', 'Referrer-Policy':'no-referrer',
      'Content-Security-Policy':"default-src 'none'; connect-src 'self'; script-src 'self'; style-src 'self'; img-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'",
      'X-FCU-Panel':'STEVAL-FCU001V1'});
    res.end(body);
  });
});
function launch() {
  console.log('STEVAL-FCU001V1   ' + address);
  if (!process.argv.includes('--open')) return;
  const exe = [process.env.ProgramFiles, process.env['ProgramFiles(x86)'], process.env.LOCALAPPDATA]
    .filter(Boolean).flatMap(d => ['Google/Chrome/Application/chrome.exe','Microsoft/Edge/Application/msedge.exe']
    .map(name => path.join(d,name))).find(p => fs.existsSync(p));
  if (exe) {
    const proc = require('node:child_process').spawn(exe, [address],{detached:true,stdio:'ignore',windowsHide:true});
    proc.on('error', () => console.log('Open in Chrome or Edge: '+address));
    proc.unref();
  }
}
server.on('error', err => {
  if (err.code !== 'EADDRINUSE') throw err;
  const probe = http.get(address, res => {
    res.resume();
    if (res.headers['x-fcu-panel'] === 'STEVAL-FCU001V1') launch();
    else { console.error('Port 8787 is already in use by another app.'); process.exitCode=1; }
  });
  probe.setTimeout(2000, () => probe.destroy());
  probe.on('error', () => { console.error('Cannot access local panel'); process.exitCode=1; });
});
server.listen(port,host,() => {launch(); console.log('Use Ctrl+C to stop the local panel.');});

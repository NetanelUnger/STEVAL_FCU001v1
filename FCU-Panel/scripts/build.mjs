import {readFile, writeFile, mkdir, readdir, lstat} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import {marked} from 'marked';
import {transform} from 'esbuild';

process.chdir(fileURLToPath(new URL('../',import.meta.url)));
const read = async name => (await readFile(name,'utf8')).replaceAll('\r\n','\n');
const page = await read('dist/index.html');
const markdown = await read('BLE.md');
const topics = markdown.trim().split(/^## /m).slice(1);
if (topics.length < 6 || /<\/?[a-z][^>]*>/i.test(markdown))
  throw Error('Expected BLE topics in Markdown without raw HTML');
const help = topics.map(topic=>{
  const [title,...body] = topic.split('\n');
  const content = marked.parse(body.join('\n'),{gfm:true,async:false})
    .replaceAll('<table>', '<div class="packetTable" tabindex="0"><table>')
    .replaceAll('</table>', '</table></div>');
  return '<details><summary>'+title.trim()+'</summary>\n'+content+'</details>';
}).join('\n');
const marker = /<!-- BLE:BEGIN -->[\s\S]*?<!-- BLE:END -->/;
if(!marker.test(page)) throw Error('Missing help markers');
const rendered = page.replace(marker,()=> '<!-- BLE:BEGIN -->\n'+help+'\n      <!-- BLE:END -->');
if(process.argv.includes('--docs')){
  await writeFile('dist/index.html',rendered);
  console.log('Updated '+topics.length+' BLE topics in the local panel.');
  process.exit(0);
}
if(page !== rendered) throw Error('BLE.md changed. Run npm run docs and commit dist/index.html.');

// The local panel is dependency-free. Only the cloud build includes the file picker.
const scripts=['wiki','protocol','bench','remote','update','app'];
const styles=['panel','bench','remote','update','wiki'];
const concat = async (files,sep) => (await Promise.all(files.map(read))).join(sep);
const js = await concat(['static/signer.js', ...scripts.map(n=>'dist/'+n+'.js')],'\n;\n');
const css = await concat([...styles.map(n=>'dist/'+n+'.css'),'static/signer.css'],'\n');
const compile = async (source,loader) => {
  const result=await transform(source,{loader,minify:true,target:'es2022',charset:'utf8',
    ...(loader==='js'?{format:'iife',define:{module:'undefined',FCU_STATIC:'true'}}:{})});
  if(result.warnings.length) throw Error(JSON.stringify(result.warnings));
  return result.code;
};
const html=rendered
  .replace(/<link rel="stylesheet"[^>]+>[\s\S]*?<\/script>(?=\s*<\/head>)/,
    '<link rel="stylesheet" href="panel.css">\n  <script defer src="panel.js"></script>')
  .replace('<!-- STATIC:SIGNER -->',await read('static/signer.html'));
if(!html.includes('id="localKeys"') || !html.includes('src="panel.js"') || html.includes('src="app.js"'))
  throw Error('Unexpected HTML entry points');
// Deliberately fail if the destination contains other files. Never publish a directory tree by glob.
const output = new Map([
  ['index.html',html],['panel.css',await compile(css,'css')],['panel.js',await compile(js,'js')],
  ['board.svg',await read('dist/board.svg')],['staticwebapp.config.json',await read('static/staticwebapp.config.json')]
]);
if (/fetch\(|\/remote\/sign|\/bench\/sign|\/ota\//.test(output.get('panel.js')))
  throw Error('Local endpoints must not appear in the Azure bundle');
await mkdir('build',{recursive:true});
if ((await lstat('build')).isSymbolicLink()) throw Error('Unexpected linked output directory');
for(const f of await readdir('build',{withFileTypes:true})){
  if (!f.isFile() || !output.has(f.name)) throw Error('Unexpected output file: '+f.name);
}
for(const [name,body] of output) await writeFile('build/'+name,body);
console.log('Static panel ready:',[...output.keys()].join(', '));

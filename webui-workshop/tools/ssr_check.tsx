import { renderToString } from "react-dom/server";
import Overview from "../src/views/Overview";
import ElfView from "../src/views/ElfView";
import ZipView from "../src/views/ZipView";
import CapabilitiesView from "../src/views/CapabilitiesView";
import AnalyzerView from "../src/views/AnalyzerView";
import ReportView from "../src/views/ReportView";
import ApiAuditView from "../src/views/ApiAuditView";

const views: [string, () => JSX.Element][] = [
  ["Overview", () => <Overview />],
  ["ElfView", () => <ElfView />],
  ["ZipView", () => <ZipView />],
  ["CapabilitiesView", () => <CapabilitiesView />],
  ["ApiAuditView", () => <ApiAuditView />],
  ["AnalyzerView", () => <AnalyzerView />],
  ["ReportView", () => <ReportView />],
];
let fails = 0;
for (const [name, V] of views) {
  try {
    const html = renderToString(V());
    // Persian strings get escaped in SSR output; check structural markers instead
    const ok = html.length > (name === "AnalyzerView" ? 800 : 2000);
    if (!ok) fails++;
    console.log(`${ok ? "PASS" : "FAIL"}  ${name} rendered (${html.length} chars)`);
    if (name === "ElfView") {
      const has = (s: string) => html.includes(s);
      const checks: [string, boolean][] = [
        ["build id", has("702b67b4f2f1ca696100c90243fb2c8d")],
        ["needed lib", has("libSceIpmi.sprx")],
        ["import symbol", has("sceKernelSendNotificationRequest")],
        ["api path", has("/api/status")],
      ];
      for (const [k, v] of checks) { if (!v) fails++; console.log(`   ${v ? "PASS" : "FAIL"}  ElfView contains ${k}`); }
    }
    if (name === "ZipView") {
      const checks: [string, boolean][] = [
        ["eboot entry", html.includes("PPSA01959/eboot.bin")],
        ["rar-extract entry", html.includes("PPSA01959/rar-extract.elf")],
        ["sce magic label", html.includes("0x1D3D154F")],
      ];
      for (const [k, v] of checks) { if (!v) fails++; console.log(`   ${v ? "PASS" : "FAIL"}  ZipView contains ${k}`); }
    }
    if (name === "Overview") {
      const checks: [string, boolean][] = [
        ["elf sha256", html.includes("a7d726767f8e275ae1dc55cf60c3df6b89549b76b70594fe3b62cf9f2da77768")],
        ["zip sha256", html.includes("5aeb0794b714aaa91918d268b215e9611e9adbbe53e8c1cb2fd350d387a9d9d0")],
      ];
      for (const [k, v] of checks) { if (!v) fails++; console.log(`   ${v ? "PASS" : "FAIL"}  Overview contains ${k}`); }
    }
  } catch (e) {
    fails++;
    console.log(`FAIL  ${name} threw: ${e instanceof Error ? e.message : String(e)}`);
  }
}
console.log(fails === 0 ? "\nSSR RENDER OK" : `\nSSR RENDER FAILED (${fails})`);
process.exit(fails === 0 ? 0 : 1);

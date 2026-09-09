"use strict";

const fs = require("fs");
const path = require("path");

function loadPlaywright() {
  try {
    return require("playwright-core");
  } catch (_error) {
    return require(path.join(process.env.CODEX_NODE_MODULES, "playwright-core"));
  }
}

async function main() {
  const edge = process.env.EDGE_PATH ||
    "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe";
  const video = path.join(__dirname, "output", "aura_ai_chat_demo.mp4");
  if (!fs.existsSync(video)) throw new Error(`Missing video: ${video}`);
  const { chromium } = loadPlaywright();
  const browser = await chromium.launch({
    executablePath: edge,
    headless: true,
    args: ["--allow-file-access-from-files"]
  });
  try {
    const page = await browser.newPage();
    await page.setContent(`<video id="video" preload="metadata"></video>`);
    const dataUrl = "data:video/mp4;base64," + fs.readFileSync(video).toString("base64");
    await page.evaluate(url => {
      document.getElementById("video").src = url;
    }, dataUrl);
    await page.waitForFunction(() => document.getElementById("video").readyState >= 1);
    const metadata = await page.evaluate(() => {
      const element = document.getElementById("video");
      return {
        durationSeconds: element.duration,
        width: element.videoWidth,
        height: element.videoHeight
      };
    });
    console.log(JSON.stringify({ ...metadata, bytes: fs.statSync(video).size }, null, 2));
  } finally {
    await browser.close();
  }
}

main().catch(error => {
  console.error(error && error.stack || error);
  process.exitCode = 1;
});

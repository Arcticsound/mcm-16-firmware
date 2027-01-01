// Builds the one self-contained page from template + core + app.
// Run: node src/build.js   (John never needs this - he just double-clicks the result.)
const fs = require("fs");
const path = require("path");
const here = __dirname;
const read = (f) => fs.readFileSync(path.join(here, f), "utf8");
let html = read("template.html")
  .replace("/*__CORE__*/", () => read("core.js"))
  .replace("/*__APP__*/", () => read("app.js"));
if (html.includes("__CORE__") || html.includes("__APP__")) throw new Error("placeholder left in output");
const out = path.join(here, "..", "dist", "MCM-16-for-Windows.html");
fs.mkdirSync(path.dirname(out), { recursive: true });
fs.writeFileSync(out, html);
console.log("wrote", out, html.length, "bytes");

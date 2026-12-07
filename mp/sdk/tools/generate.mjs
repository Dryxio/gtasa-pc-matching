// Writes src/protocol.ts from mp/schema/api.json: the events and calls as TypeScript types.
// Run it after changing the schema: node mp/sdk/tools/generate.mjs
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const schema = JSON.parse(readFileSync(join(here, "../../schema/api.json"), "utf8"));

const simple = { player: "number", int: "number", number: "number", text: "string", bool: "boolean", position: "[number, number, number]", any: "unknown" };

// A schema type as TypeScript, and whether it may be left out.
function typeOf(text) {
  let type = text.trim();
  const optional = type.endsWith("?");
  if (optional) type = type.slice(0, -1);
  let lists = 0;
  while (type.endsWith("[]")) {
    type = type.slice(0, -2);
    lists++;
  }
  let out;
  if (type.startsWith("{")) {
    const fields = type.slice(1, -1).split(",").map((field) => {
      const [name, of] = field.split(":").map((part) => part.trim());
      const inner = typeOf(of);
      return `${name}${inner.optional ? "?" : ""}: ${inner.type}`;
    });
    out = `{ ${fields.join("; ")} }`;
  } else {
    out = simple[type];
    if (!out) throw new Error(`unknown type ${text}`);
  }
  return { type: out + "[]".repeat(lists), optional };
}

function block(kind, entries) {
  let out = "";
  for (const [name, entry] of Object.entries(entries)) {
    out += `  /** ${entry.doc} */\n  ${name}: {\n`;
    for (const [field, of] of Object.entries(entry.fields)) {
      const { type, optional } = typeOf(of.type);
      if (of.doc) out += `    /** ${of.doc} */\n`;
      out += `    ${field}${optional ? "?" : ""}: ${type};\n`;
    }
    out += "  };\n";
  }
  return `export interface ${kind} {\n${out}}\n`;
}

const text =
  "// Written by tools/generate.mjs from mp/schema/api.json: don't edit it, edit the schema.\n\n" +
  "/** What the server tells a gamemode. */\n" + block("Events", schema.events) +
  "\n/** What a gamemode asks of the server. */\n" + block("Calls", schema.calls);
writeFileSync(join(here, "../src/protocol.ts"), text);
console.error(`protocol.ts: ${Object.keys(schema.events).length} events, ${Object.keys(schema.calls).length} calls`);

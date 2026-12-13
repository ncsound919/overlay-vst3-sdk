// Self-Synth plugin UI — entry point — AGPL-3.0-or-later
import { StrictMode } from "react";
import { createRoot } from "react-dom/client";

// Design tokens must be the first CSS import so font-face rules apply globally.
import "../../../packages/design/tokens.css";

import "./styles/global.css";
import "./styles/components.css";
import { App } from "./App";

const root = document.getElementById("root");
if (!root) throw new Error("Root element #root not found");

createRoot(root).render(
  <StrictMode>
    <App />
  </StrictMode>,
);

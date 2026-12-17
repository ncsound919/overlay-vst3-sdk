import { createRoot } from "react-dom/client";
import App from "./App";
import "./styles/fonts.css";
import "./styles/tokens.css";
import "./styles.css";
import "./controls.css";

createRoot(document.getElementById("root")!).render(<App />);

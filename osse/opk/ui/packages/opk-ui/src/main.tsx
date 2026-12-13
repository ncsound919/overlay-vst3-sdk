import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';
import { App } from './App';
import { SurfaceLab } from './SurfaceLab';
// Self-hosted so the embedded UI renders identically with no network access.
import './fonts.css';
import './styles.css';

// ?lab=1 is a browser-only design review route; a DAW never has a query string.
const lab = new URLSearchParams(window.location.search).get('lab') === '1';

createRoot(document.getElementById('root')!).render(
  <StrictMode>{lab ? <SurfaceLab /> : <App />}</StrictMode>,
);

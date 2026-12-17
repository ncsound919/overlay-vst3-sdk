import { createRoot } from 'react-dom/client';
import { connectBridge } from './bridge';
import { DrumOPanel } from './DrumOPanel';
import './index.css';

connectBridge();

const root = document.getElementById('root');
if (root) {
  createRoot(root).render(<DrumOPanel />);
} else {
  console.error('DrumO: #root element not found');
}

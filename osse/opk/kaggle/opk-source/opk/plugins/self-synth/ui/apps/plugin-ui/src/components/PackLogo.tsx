// PackLogo.tsx — per-pack SVG emblems — AGPL-3.0-or-later
//
// Each emblem is a pure geometry symbol in currentColor so it respects
// the active --ss-accent token. No external assets.

export interface PackLogoProps {
  packId: string;
  size?: number;
  className?: string;
}

export function PackLogo({ packId, size = 32, className }: PackLogoProps) {
  const s = size;
  const common = { width: s, height: s, viewBox: "0 0 32 32", fill: "none", "aria-hidden": true as const, className };

  switch (packId) {
    case "synth-80s":
      return (
        <svg {...common}>
          {/* Neon wireframe grid horizon + retro synth sun */}
          <circle cx="16" cy="13" r="6" stroke="currentColor" strokeWidth="1.5" />
          <line x1="4" y1="20" x2="28" y2="20" stroke="currentColor" strokeWidth="1" />
          <line x1="4" y1="24" x2="28" y2="24" stroke="currentColor" strokeWidth="0.75" />
          <line x1="4" y1="27" x2="28" y2="27" stroke="currentColor" strokeWidth="0.5" />
          <line x1="10" y1="20" x2="8" y2="30" stroke="currentColor" strokeWidth="0.75" />
          <line x1="16" y1="20" x2="16" y2="30" stroke="currentColor" strokeWidth="0.75" />
          <line x1="22" y1="20" x2="24" y2="30" stroke="currentColor" strokeWidth="0.75" />
        </svg>
      );

    case "yacht-rock-80s":
      return (
        <svg {...common}>
          {/* Coastal sunset sail */}
          <circle cx="16" cy="20" r="8" stroke="currentColor" strokeWidth="1.5" />
          <line x1="16" y1="4" x2="16" y2="20" stroke="currentColor" strokeWidth="1.5" />
          <path d="M16 6 L26 18 L16 20 Z" stroke="currentColor" strokeWidth="1" fill="none" />
          <path d="M16 10 L8 20 L16 20 Z" stroke="currentColor" strokeWidth="1" fill="currentColor" fillOpacity="0.2" />
        </svg>
      );

    case "neo-soul":
      return (
        <svg {...common}>
          {/* Vinyl record + amber flame */}
          <circle cx="16" cy="17" r="10" stroke="currentColor" strokeWidth="1.5" />
          <circle cx="16" cy="17" r="3" stroke="currentColor" strokeWidth="1" />
          <circle cx="16" cy="17" r="1" fill="currentColor" />
          <path d="M16 7 C14 4 12 2 14 0 C15 3 18 4 16 7Z" fill="currentColor" fillOpacity="0.8" />
        </svg>
      );

    case "synth-70s":
      return (
        <svg {...common}>
          {/* Analog tape reel + 70s prism stripe */}
          <circle cx="16" cy="16" r="10" stroke="currentColor" strokeWidth="1.5" />
          <circle cx="16" cy="16" r="4" stroke="currentColor" strokeWidth="1" />
          <line x1="16" y1="6" x2="16" y2="12" stroke="currentColor" strokeWidth="1.5" />
          <line x1="22.6" y1="9.4" x2="19.1" y2="12.9" stroke="currentColor" strokeWidth="1.5" />
          <line x1="9.4" y1="9.4" x2="12.9" y2="12.9" stroke="currentColor" strokeWidth="1.5" />
          <rect x="4" y="27" width="6" height="2" rx="0.5" fill="currentColor" />
          <rect x="11" y="27" width="10" height="2" rx="0.5" fill="currentColor" fillOpacity="0.6" />
          <rect x="22" y="27" width="6" height="2" rx="0.5" fill="currentColor" fillOpacity="0.3" />
        </svg>
      );

    case "cinematic":
      return (
        <svg {...common}>
          {/* Film frame + anamorphic flare */}
          <rect x="4" y="8" width="24" height="16" rx="1" stroke="currentColor" strokeWidth="1.5" />
          <rect x="4" y="8" width="4" height="3" fill="currentColor" fillOpacity="0.5" />
          <rect x="4" y="13" width="4" height="3" fill="currentColor" fillOpacity="0.5" />
          <rect x="4" y="18" width="4" height="3" fill="currentColor" fillOpacity="0.5" />
          <rect x="24" y="8" width="4" height="3" fill="currentColor" fillOpacity="0.5" />
          <rect x="24" y="13" width="4" height="3" fill="currentColor" fillOpacity="0.5" />
          <rect x="24" y="18" width="4" height="3" fill="currentColor" fillOpacity="0.5" />
          <line x1="2" y1="16" x2="30" y2="16" stroke="currentColor" strokeWidth="0.75" strokeDasharray="1 2" />
        </svg>
      );

    case "vibes":
      return (
        <svg {...common}>
          {/* Lofi cassette + palm silhouette */}
          <rect x="5" y="10" width="22" height="14" rx="2" stroke="currentColor" strokeWidth="1.5" />
          <circle cx="11" cy="17" r="3" stroke="currentColor" strokeWidth="1" />
          <circle cx="21" cy="17" r="3" stroke="currentColor" strokeWidth="1" />
          <line x1="14" y1="17" x2="18" y2="17" stroke="currentColor" strokeWidth="1" />
          <rect x="13" y="10" width="6" height="2" rx="0.5" fill="currentColor" fillOpacity="0.4" />
          {/* Palm tree top */}
          <path d="M24 6 C22 4 20 5 20 7" stroke="currentColor" strokeWidth="1" strokeLinecap="round" />
          <path d="M24 6 C26 4 28 5 27 7" stroke="currentColor" strokeWidth="1" strokeLinecap="round" />
          <line x1="24" y1="4" x2="24" y2="10" stroke="currentColor" strokeWidth="1" />
        </svg>
      );

    case "house":
      return (
        <svg {...common}>
          {/* Turntable slipmat + beat grid */}
          <circle cx="16" cy="17" r="10" stroke="currentColor" strokeWidth="1.5" />
          <circle cx="16" cy="17" r="6" stroke="currentColor" strokeWidth="0.75" />
          <circle cx="16" cy="17" r="2" fill="currentColor" />
          <line x1="6" y1="6" x2="10" y2="6" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round" />
          <line x1="12" y1="6" x2="16" y2="6" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round" />
          <line x1="18" y1="6" x2="22" y2="6" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round" />
          <line x1="24" y1="6" x2="26" y2="6" stroke="currentColor" strokeWidth="1" strokeLinecap="round" />
        </svg>
      );

    case "synth-90s":
      return (
        <svg {...common}>
          {/* Rave laser polygon + rave triangle */}
          <polygon points="16,4 28,26 4,26" stroke="currentColor" strokeWidth="1.5" fill="none" />
          <polygon points="16,10 24,22 8,22" stroke="currentColor" strokeWidth="1" fill="currentColor" fillOpacity="0.15" />
          <line x1="16" y1="4" x2="4" y2="4" stroke="currentColor" strokeWidth="0.75" strokeDasharray="2 2" />
          <line x1="28" y1="26" x2="28" y2="4" stroke="currentColor" strokeWidth="0.75" strokeDasharray="2 2" />
        </svg>
      );

    default:
      return (
        <svg {...common}>
          <rect x="8" y="8" width="16" height="16" rx="2" stroke="currentColor" strokeWidth="1.5" />
        </svg>
      );
  }
}

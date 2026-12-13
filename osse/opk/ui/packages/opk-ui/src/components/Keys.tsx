import { useState } from 'react';
import { send } from '../bridge';

const START_NOTE = 48; // C3
const NOTE_COUNT = 25; // two octaves + the top C
const BLACK = new Set([1, 3, 6, 8, 10]);
const NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

function noteName(note: number): string {
  return `${NAMES[note % 12]}${Math.floor(note / 12) - 1}`;
}

export function Keys() {
  const [active, setActive] = useState<number | null>(null);

  const press = (note: number) => {
    setActive(note);
    send({ type: 'note.on', note, velocity: 0.8 });
  };

  const release = (note: number) => {
    if (active === note) setActive(null);
    send({ type: 'note.off', note });
  };

  return (
    <div className="keys" role="group" aria-label="Keyboard">
      {Array.from({ length: NOTE_COUNT }, (_, index) => START_NOTE + index).map((note) => (
        <button
          key={note}
          type="button"
          className={`key${BLACK.has(note % 12) ? ' key-black' : ''}${active === note ? ' is-active' : ''}`}
          aria-label={noteName(note)}
          onPointerDown={() => press(note)}
          onPointerUp={() => release(note)}
          onPointerLeave={() => active === note && release(note)}
          onPointerCancel={() => release(note)}
        >
          {note % 12 === 0 ? noteName(note) : ''}
        </button>
      ))}
    </div>
  );
}

import { createContext, useContext, useEffect, useState, type ReactNode } from "react";
import * as Juce from "./opkBridge";
import { backend, toOpkId } from "./opkBridge";

const startMidiLearn = Juce.getNativeFunction("startMidiLearn");
const clearMidiLearn = Juce.getNativeFunction("clearMidiLearn");
const getMidiMap = Juce.getNativeFunction("getMidiMap");

type Mappings = Record<string, number>;
type OpenMenu = (id: string, x: number, y: number) => void;

const MenuContext = createContext<OpenMenu>(() => {});
const MapContext = createContext<Mappings>({});

export function useMidiMenu(): OpenMenu {
  return useContext(MenuContext);
}

export function useMidiMapping(id: string): number | undefined {
  return useContext(MapContext)[toOpkId(id)];
}

// Right-click any parameter control to open the MIDI-learn menu.
export function MidiLearnProvider({ children }: { children: ReactNode }) {
  const [menu, setMenu] = useState<{ id: string; x: number; y: number } | null>(null);
  const [mappings, setMappings] = useState<Mappings>({});
  const [learning, setLearning] = useState<string | null>(null);

  useEffect(() => {
    void getMidiMap().then((map: Mappings | null) => setMappings(map ?? {}));
    const handle = backend.addEventListener("midiMap", (payload: Mappings) => {
      setMappings(payload ?? {});
      setLearning(null);
    });
    return () => backend.removeEventListener(handle);
  }, []);

  useEffect(() => {
    if (!menu) return;
    const close = () => setMenu(null);
    window.addEventListener("pointerdown", close);
    return () => window.removeEventListener("pointerdown", close);
  }, [menu]);

  return (
    <MenuContext.Provider value={(id, x, y) => setMenu({ id, x, y })}>
      <MapContext.Provider value={mappings}>
        {children}

        {menu && (
          <div
            className="midi-menu"
            style={{ left: menu.x, top: menu.y }}
            onPointerDown={(e) => e.stopPropagation()}
          >
            <div className="midi-menu-title">{menu.id}</div>
            <button
              onClick={async () => {
                await startMidiLearn(toOpkId(menu.id));
                setLearning(menu.id);
                setMenu(null);
              }}
            >
              MIDI learn
            </button>
            {mappings[toOpkId(menu.id)] !== undefined && (
              <button
                onClick={async () => {
                  await clearMidiLearn(toOpkId(menu.id));
                  setMappings((m) => {
                    const copy = { ...m };
                    delete copy[toOpkId(menu.id)];
                    return copy;
                  });
                  setMenu(null);
                }}
              >
                Clear (CC {mappings[toOpkId(menu.id)]})
              </button>
            )}
          </div>
        )}

        {learning && <div className="midi-learning">move a CC to bind “{learning}”…</div>}
      </MapContext.Provider>
    </MenuContext.Provider>
  );
}

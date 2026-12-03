import { create } from 'zustand';
import AsyncStorage from '@react-native-async-storage/async-storage';

const STORAGE_KEY = 'c3.events.v1';

function save(events) {
  return AsyncStorage.setItem(STORAGE_KEY, JSON.stringify(events));
}

/*
 * Demo events, kept on this phone. Screens read with
 *   const events = useEventsStore(state => state.events);
 * and change them only through the actions below.
 */
export const useEventsStore = create((set, get) => ({
  events: [],
  isLoaded: false,

  loadEvents: async () => {
    const raw = await AsyncStorage.getItem(STORAGE_KEY);
    set({ events: raw ? JSON.parse(raw) : [], isLoaded: true });
  },

  createDemoEvent: async name => {
    const event = { id: `e${Date.now()}`, name: name.trim(), createdAt: Date.now(), photoCount: 0 };
    const events = [event, ...get().events];
    set({ events });
    await save(events);
    return event;
  },

  setPhotoCount: (id, photoCount) => {
    const events = get().events.map(event => (event.id === id ? { ...event, photoCount } : event));
    set({ events });
    save(events);
  },

  deleteEvent: async id => {
    const events = get().events.filter(event => event.id !== id);
    set({ events });
    await save(events);
  },
}));

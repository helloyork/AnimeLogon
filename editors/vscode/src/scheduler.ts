// When the checks of each project run. A request waits a moment for the next one (saving several
// files at once checks the project once), a project is never checked twice at the same time, and
// a request made while its check runs gives one more check after it, so the last save is always
// the one the problems show. Plain Node: the unit tests run it with their own clock.

export interface Timers {
  set(callback: () => void, ms: number): unknown;
  clear(handle: unknown): void;
}

const realTimers: Timers = {
  set: (callback, ms) => setTimeout(callback, ms),
  clear: (handle) => clearTimeout(handle as NodeJS.Timeout),
};

interface State {
  timer?: unknown;
  running: boolean;
  again: boolean;
}

export class Scheduler {
  private readonly states = new Map<string, State>();
  private disposed = false;

  /**
   * @param work checks one project; the scheduler waits for it before checking that project again
   * @param delay milliseconds a request waits for the next one
   */
  constructor(
    private readonly work: (root: string) => Promise<void>,
    private readonly delay = 400,
    private readonly timers: Timers = realTimers,
  ) {}

  /** Checks the project at `root` soon. */
  request(root: string, delay = this.delay): void {
    if (this.disposed) return;
    const key = root.toLowerCase();
    let state = this.states.get(key);
    if (!state) this.states.set(key, (state = { running: false, again: false }));
    if (state.running) {
      state.again = true;
      return;
    }
    if (state.timer !== undefined) this.timers.clear(state.timer);
    state.timer = this.timers.set(() => {
      state.timer = undefined;
      void this.run(root, state);
    }, delay);
  }

  /** Whether a check of the project at `root` is waiting or running. */
  busy(root: string): boolean {
    const state = this.states.get(root.toLowerCase());
    return !!state && (state.running || state.timer !== undefined);
  }

  dispose(): void {
    this.disposed = true;
    for (const state of this.states.values()) if (state.timer !== undefined) this.timers.clear(state.timer);
    this.states.clear();
  }

  private async run(root: string, state: State): Promise<void> {
    state.running = true;
    try {
      await this.work(root);
    } catch {
      // The work reports its own failures.
    } finally {
      state.running = false;
      if (state.again) {
        state.again = false;
        this.request(root, 0);
      }
    }
  }
}

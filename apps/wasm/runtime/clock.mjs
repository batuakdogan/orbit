// Convert elapsed wall time once per sample. Never sum rounded timer intervals.
export class PlaybackClock {
  speed = 1;
  #origin;
  #start;
  #end;

  anchor(cursor, horizon, now) {
    this.#origin = BigInt(cursor);
    this.#end = BigInt(horizon);
    this.#start = now;
  }

  target(now) {
    const elapsed = Math.max(0, now - this.#start);
    const target = this.#origin + BigInt(Math.floor(elapsed * 1000 * this.speed));
    return target < this.#end ? target : this.#end;
  }

  change(speed, now) {
    this.anchor(this.target(now), this.#end, now);
    this.speed = speed;
  }
}

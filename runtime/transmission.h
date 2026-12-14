/* Five-speed Infernus. Speeds use the demo's distance-per-tick scale. */
struct GearBand {
  int limit, up, down;
};
enum { FORWARD_GEARS = 5, SPEED_SCALE = 256 };
static struct GearBand gears[FORWARD_GEARS + 1];

static int forward_gears=5, boost_flags=2;

static void init_gear_ratios(int forward_limit, int reverse_limit) {
  int top = forward_limit * SPEED_SCALE;
  for (int i = 1; i <= forward_gears; i++) {
    struct GearBand *gear = &gears[i];
    int previous = i==1 ? 0 : gears[i - 1].limit;
    gear->limit = top * i / forward_gears;
    int span = gear->limit - previous;
    gear->up = top;
    if (i < forward_gears) {
      gear->up = previous + span * 6667 / 10000;
      gears[i + 1].down = previous + span * 42 / 100;
    }
  }
  // Reverse crossover in demo units. reVC uses -0.01 in its own units.
  gears[0] = (struct GearBand){reverse_limit * SPEED_SCALE, -SPEED_SCALE,
                               reverse_limit * SPEED_SCALE};
  gears[1].down = gears[0].up;
}

static int select_gear(int gear, int speed) {
  int scaled = speed * SPEED_SCALE;
  if (gear > forward_gears)return forward_gears;
  if (gear < forward_gears && scaled > gears[gear].up)
    return gear + 1;
  if (gear > 0 && scaled < gears[gear].down)
    return gear - 1;
  return gear;
}

/* Forward throttle branch for this car's 2G_BOOST flag. */
static int forward_acceleration(int gear, int speed) {
  if (gear == 0)
    gear = 1;
  int velocity = speed * SPEED_SCALE;
  int limit = gears[gear].limit;
  if (velocity >= limit)
    return 0;
  int band = gear == forward_gears ? limit : limit * 4;
  int boost=100;
  if (boost_flags&2)boost=gear==1?160:gear==2?130:100;
  else if ((boost_flags&1) && gear==1)boost=130;
  int divisor = band * 100;
  return (2 * boost * (band - velocity) + divisor - 1) / divisor;
}

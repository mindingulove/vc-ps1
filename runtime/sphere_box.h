/* reVC Collision.cpp, CCollision::TestSphereBox, in 1/64 metre units.
 * Bounds touching on one axis still advance to the narrow phase. */
static int test_sphere_box(const int center[3], int radius,
                           const short lo[3], const short hi[3]) {
  if (center[0] + radius < lo[0]) return 0;
  if (center[0] - radius > hi[0]) return 0;
  if (center[1] + radius < lo[1]) return 0;
  if (center[1] - radius > hi[1]) return 0;
  if (center[2] + radius < lo[2]) return 0;
  if (center[2] - radius > hi[2]) return 0;
  return 1;
}

/* CCollision::ProcessSphereBox. Positions are 1/64 m, normals are Q12.
 * Material and piece IDs live on the caller's PS1 hull and world primitive. */
struct SphereBoxContact {
  int point[3], normal[3], depth;
};

static int process_sphere_box(const int center[3], int radius,
                              const short lo[3], const short hi[3],
                              struct SphereBoxContact *hit, int *min_sq) {
  if (!test_sphere_box(center, radius, lo, hi))
    return 0;
  int dist[3], nearest[3], sq = 0;
  for (int k = 0; k < 3; k++) {
    nearest[k] = bound(center[k], lo[k], hi[k]);
    dist[k] = center[k] - nearest[k];
    sq += dist[k] * dist[k];
  }
  int inside = sq == 0;
  if (inside) {
    for (int k = 0; k < 3; k++) {
      dist[k] = center[k] - (lo[k] + hi[k]) / 2;
      sq += dist[k] * dist[k];
    }
  }
  if (sq >= *min_sq)
    return 0;
  /* Extra fractional bits keep diagonal normals close to unit length.
   * Caller supplies small, centred prop boxes and retail vehicle probes. */
  int len_q6 = root_int((unsigned)sq << 12);
  for (int k = 0; k < 3; k++)
    hit->normal[k] = len_q6 ? dist[k] * 262144 / len_q6 : (k == 0 ? 4096 : 0);
  if (inside) {
    hit->depth = 0;
    for (int k = 0; k < 3; k++) {
      hit->point[k] = center[k] - hit->normal[k] / 64;
      int depth = dist[k] > 0 ? hi[k] - center[k] : center[k] - lo[k];
      if (depth > hit->depth)
        hit->depth = depth;
    }
  } else {
    for (int k = 0; k < 3; k++)
      hit->point[k] = nearest[k];
    hit->depth = radius - len_q6 / 64;
    *min_sq = sq;
  }
  return 1;
}


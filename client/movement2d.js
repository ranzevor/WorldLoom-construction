import { LocalKinematicPredictor, SKIN_EPS, clamp, minCell, maxCell } from "./movement.js";
import { KinButtons } from "./wlst_codec.js";

export class Movement2D extends LocalKinematicPredictor {
  moveAndSlide2D(state, pos, half, vel, dt, dropPlatform) {
    // 2D strata uses Y-down (+Y downward into ground, -Y upward into sky),
    // isomorphic to server SweptAABB2D Y-up transform (y_up = -y_down, ty = -uy - 1).
    let onGround = false;
    let inFluid = false;
    let onClimbable = false;
    const maxMove = Math.max(Math.abs(vel[0] * dt), Math.abs(vel[1] * dt));
    const substeps = clamp(Math.ceil(maxMove / 0.4), 1, 16);
    const subDt = dt / substeps;

    for (let s = 0; s < substeps; s++) {
      // 1. Vertical sweep first (Y-down)
      const prevBottom = pos[1] + half[1];
      const dy = vel[1] * subDt;
      const targetY = pos[1] + dy;
      const x0 = minCell(pos[0] - half[0]), x1 = maxCell(pos[0] + half[0]);

      if (dy > 0) {
        const ys = minCell(prevBottom), ye = maxCell(targetY + half[1]);
        let landedY = targetY;
        let landed = false;
        for (let y = ys; y <= ye && !landed; y++) {
          for (let x = x0; x <= x1; x++) {
            const c = state.queryCollisionCell(x, y, 0);
            if (c.solid) {
              landedY = y - half[1] - SKIN_EPS;
              onGround = true;
              landed = true;
              break;
            }
            if (c.platform && !dropPlatform && prevBottom <= y + 0.05) {
              landedY = y - half[1] - SKIN_EPS;
              onGround = true;
              landed = true;
              break;
            }
          }
        }
        if (landed) vel[1] = 0;
        pos[1] = landedY;
      } else if (dy < 0) {
        const ys = maxCell(pos[1] - half[1]), ye = minCell(targetY - half[1]);
        let hitY = targetY;
        let bumped = false;
        for (let y = ys; y >= ye && !bumped; y--) {
          for (let x = x0; x <= x1; x++) {
            if (state.queryCollisionCell(x, y, 0).solid) {
              hitY = (y + 1) + half[1] + SKIN_EPS;
              vel[1] = 0;
              bumped = true;
              break;
            }
          }
        }
        pos[1] = hitY;
      }

      // 2. Horizontal sweep
      const dx = vel[0] * subDt;
      const targetX = pos[0] + dx;
      const y0 = minCell(pos[1] - half[1]), y1 = maxCell(pos[1] + half[1]);
      if (dx > 0) {
        const xs = minCell(pos[0] + half[0]), xe = maxCell(targetX + half[0]);
        let hitX = targetX, hit = false;
        for (let x = xs; x <= xe && !hit; x++) {
          for (let y = y0; y <= y1; y++) {
            if (state.queryCollisionCell(x, y, 0).solid) {
              hitX = x - half[0] - SKIN_EPS;
              vel[0] = 0; hit = true; break;
            }
          }
        }
        pos[0] = hitX;
      } else if (dx < 0) {
        const xs = maxCell(pos[0] - half[0]), xe = minCell(targetX - half[0]);
        let hitX = targetX, hit = false;
        for (let x = xs; x >= xe && !hit; x--) {
          for (let y = y0; y <= y1; y++) {
            if (state.queryCollisionCell(x, y, 0).solid) {
              hitX = (x + 1) + half[0] + SKIN_EPS;
              vel[0] = 0; hit = true; break;
            }
          }
        }
        pos[0] = hitX;
      }

      const fx0 = minCell(pos[0] - half[0]), fx1 = maxCell(pos[0] + half[0]);
      const fy0 = minCell(pos[1] - half[1]), fy1 = maxCell(pos[1] + half[1]);
      for (let y = fy0; y <= fy1; y++) {
        for (let x = fx0; x <= fx1; x++) {
          const c = state.queryCollisionCell(x, y, 0);
          if (c.fluid) inFluid = true;
          if (c.climbable) onClimbable = true;
        }
      }
    }

    // Immediate downward contact probe at rest
    if (!onGround && vel[1] >= 0) {
      const probeY = maxCell(pos[1] + half[1] + 0.02);
      const x0 = minCell(pos[0] - half[0]), x1 = maxCell(pos[0] + half[0]);
      for (let x = x0; x <= x1; x++) {
        const c = state.queryCollisionCell(x, probeY, 0);
        if (c.solid || (c.platform && !dropPlatform && pos[1] + half[1] <= probeY + 0.05)) {
          onGround = true;
          break;
        }
      }
    }
    return { onGround, inFluid, onClimbable };
  }

  integrate(state, inp, dt, speed, gravScale, jumpPressed, glideReq, jumpRising, gear) {
    const dropPlat = (inp.buttonsMask & KinButtons.DROP_PLATFORM) !== 0;
    const half = [0.35, 0.9, 0.35];
    const ix = clamp(inp.moveX, -1, 1);
    const iy = clamp(inp.moveY, -1, 1);
    this.vx = ix * speed;
    this.vz = 0;
    if (this.onClimbable) {
      this.vy = iy * 4.8;
      this.gliding = false;
    } else if (this.inFluid) {
      this.vy = jumpPressed ? -4.5 : Math.min(3.5, this.vy + 7.0 * gravScale * dt);
      this.gliding = false;
    } else {
      if (this.jumpBufferTimer > 0 && this.coyoteTimer > 0) {
        this.vy = -(8.8 * 1.08);
        this.onGround = false;
        this.coyoteTimer = 0;
        this.jumpBufferTimer = 0;
      } else if (jumpRising && gear.hasDoubleJump && !this.onGround && !this.airJumpUsed) {
        this.vy = -(8.8 * 0.96);
        this.airJumpUsed = true;
      }
      this.vy += 24.0 * gravScale * dt;
      if (glideReq && gear.hasWings && this.wingTicks > 0 && this.vy > 2.2) {
        this.vy = 2.2;
        this.gliding = true;
        this.wingTicks -= 1;
      } else {
        this.gliding = false;
      }
      this.vy = Math.min(this.vy, 48.0);
    }
    const pos = [this.x, this.y, 0];
    const vel = [this.vx, this.vy, 0];
    const res = this.moveAndSlide2D(state, pos, half, vel, dt, dropPlat);
    this.x = pos[0]; this.y = pos[1]; this.z = 0;
    this.vx = vel[0]; this.vy = vel[1]; this.vz = 0;
    this.onGround = res.onGround;
    this.inFluid = res.inFluid;
    this.onClimbable = res.onClimbable;
  }

  readDirection(keys, cmd) {
    cmd.moveX = (keys.has("right") ? 1 : 0) - (keys.has("left") ? 1 : 0);
    cmd.moveY = (keys.has("back") ? 1 : 0) - (keys.has("forward") ? 1 : 0);
    if (keys.has("platform_drop")) cmd.buttonsMask |= KinButtons.DROP_PLATFORM;
  }
}

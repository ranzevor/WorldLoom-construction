import { LocalKinematicPredictor, SKIN_EPS, clamp, minCell, maxCell } from "./movement.js";

export class Movement3D extends LocalKinematicPredictor {
  overlapsSolid3D(state, pos, half) {
    const x0 = minCell(pos[0] - half[0]), x1 = maxCell(pos[0] + half[0]);
    const y0 = minCell(pos[1] - half[1]), y1 = maxCell(pos[1] + half[1]);
    const z0 = minCell(pos[2] - half[2]), z1 = maxCell(pos[2] + half[2]);
    for (let y = y0; y <= y1; y++) {
      for (let z = z0; z <= z1; z++) {
        for (let x = x0; x <= x1; x++) {
          if (state.queryCollisionCell(x, y, z).solid) return true;
        }
      }
    }
    return false;
  }

  sweep3DY(state, pos, half, dy) {
    if (dy === 0) return { y: pos[1], hit: false };
    const targetY = pos[1] + dy;
    const x0 = minCell(pos[0] - half[0]), x1 = maxCell(pos[0] + half[0]);
    const z0 = minCell(pos[2] - half[2]), z1 = maxCell(pos[2] + half[2]);
    if (dy < 0) {
      const ys = maxCell(pos[1] - half[1]), ye = minCell(targetY - half[1]);
      for (let y = ys; y >= ye; y--) {
        for (let z = z0; z <= z1; z++) {
          for (let x = x0; x <= x1; x++) {
            if (state.queryCollisionCell(x, y, z).solid) {
              return { y: (y + 1) + half[1] + SKIN_EPS, hit: true };
            }
          }
        }
      }
    } else {
      const ys = minCell(pos[1] + half[1]), ye = maxCell(targetY + half[1]);
      for (let y = ys; y <= ye; y++) {
        for (let z = z0; z <= z1; z++) {
          for (let x = x0; x <= x1; x++) {
            if (state.queryCollisionCell(x, y, z).solid) {
              return { y: y - half[1] - SKIN_EPS, hit: true };
            }
          }
        }
      }
    }
    return { y: targetY, hit: false };
  }

  sweep3DX(state, pos, half, dx) {
    if (dx === 0) return { x: pos[0], hit: false };
    const targetX = pos[0] + dx;
    const y0 = minCell(pos[1] - half[1]), y1 = maxCell(pos[1] + half[1]);
    const z0 = minCell(pos[2] - half[2]), z1 = maxCell(pos[2] + half[2]);
    if (dx > 0) {
      const xs = minCell(pos[0] + half[0]), xe = maxCell(targetX + half[0]);
      for (let x = xs; x <= xe; x++) {
        for (let y = y0; y <= y1; y++) {
          for (let z = z0; z <= z1; z++) {
            if (state.queryCollisionCell(x, y, z).solid) {
              return { x: x - half[0] - SKIN_EPS, hit: true };
            }
          }
        }
      }
    } else {
      const xs = maxCell(pos[0] - half[0]), xe = minCell(targetX - half[0]);
      for (let x = xs; x >= xe; x--) {
        for (let y = y0; y <= y1; y++) {
          for (let z = z0; z <= z1; z++) {
            if (state.queryCollisionCell(x, y, z).solid) {
              return { x: (x + 1) + half[0] + SKIN_EPS, hit: true };
            }
          }
        }
      }
    }
    return { x: targetX, hit: false };
  }

  sweep3DZ(state, pos, half, dz) {
    if (dz === 0) return { z: pos[2], hit: false };
    const targetZ = pos[2] + dz;
    const x0 = minCell(pos[0] - half[0]), x1 = maxCell(pos[0] + half[0]);
    const y0 = minCell(pos[1] - half[1]), y1 = maxCell(pos[1] + half[1]);
    if (dz > 0) {
      const zs = minCell(pos[2] + half[2]), ze = maxCell(targetZ + half[2]);
      for (let z = zs; z <= ze; z++) {
        for (let y = y0; y <= y1; y++) {
          for (let x = x0; x <= x1; x++) {
            if (state.queryCollisionCell(x, y, z).solid) {
              return { z: z - half[2] - SKIN_EPS, hit: true };
            }
          }
        }
      }
    } else {
      const zs = maxCell(pos[2] - half[2]), ze = minCell(targetZ - half[2]);
      for (let z = zs; z >= ze; z--) {
        for (let y = y0; y <= y1; y++) {
          for (let x = x0; x <= x1; x++) {
            if (state.queryCollisionCell(x, y, z).solid) {
              return { z: (z + 1) + half[2] + SKIN_EPS, hit: true };
            }
          }
        }
      }
    }
    return { z: targetZ, hit: false };
  }

  moveAndSlide3D(state, pos, half, vel, dt, stepHeight = 0.55) {
    let onGround = false;
    if (vel[1] <= 0 && this.overlapsSolid3D(state, [pos[0], pos[1] - 0.01, pos[2]], half)) {
      onGround = true;
    }
    const maxMove = Math.max(Math.abs(vel[0] * dt), Math.abs(vel[1] * dt), Math.abs(vel[2] * dt));
    const substeps = clamp(Math.ceil(maxMove / 0.4), 1, 16);
    const subDt = dt / substeps;
    let inFluid = false;

    for (let s = 0; s < substeps; s++) {
      const groundBefore = onGround;
      // 1. Vertical axis first (exact match to SweptAABB3D::MoveAndSlide)
      const dy = vel[1] * subDt;
      const ry = this.sweep3DY(state, pos, half, dy);
      pos[1] = ry.y;
      if (ry.hit) {
        if (dy < 0) onGround = true;
        vel[1] = 0;
      }

      // 2. Horizontal axes with step-up probe when grounded
      const savedPos = [pos[0], pos[1], pos[2]];
      const savedVel = [vel[0], vel[1], vel[2]];
      const dx = vel[0] * subDt;
      const dz = vel[2] * subDt;
      let rx = this.sweep3DX(state, pos, half, dx);
      pos[0] = rx.x;
      let rz = this.sweep3DZ(state, pos, half, dz);
      pos[2] = rz.z;
      let wallX = rx.hit;
      let wallZ = rz.hit;

      if ((wallX || wallZ) && (groundBefore || onGround) && stepHeight > 0) {
        const lift = this.sweep3DY(state, savedPos, half, stepHeight);
        if (lift.y - savedPos[1] > 0.05) {
          const stepPos = [savedPos[0], lift.y, savedPos[2]];
          const srx = this.sweep3DX(state, stepPos, half, dx);
          stepPos[0] = srx.x;
          const srz = this.sweep3DZ(state, stepPos, half, dz);
          stepPos[2] = srz.z;
          const drop = this.sweep3DY(state, stepPos, half, -(lift.y - savedPos[1]));
          stepPos[1] = drop.y;
          const flatDist2 = (pos[0] - savedPos[0]) ** 2 + (pos[2] - savedPos[2]) ** 2;
          const stepDist2 = (stepPos[0] - savedPos[0]) ** 2 + (stepPos[2] - savedPos[2]) ** 2;
          if (stepDist2 > flatDist2 + 1e-5) {
            pos[0] = stepPos[0]; pos[1] = stepPos[1]; pos[2] = stepPos[2];
            vel[0] = srx.hit ? 0 : savedVel[0];
            vel[2] = srz.hit ? 0 : savedVel[2];
            onGround = drop.hit;
            wallX = srx.hit;
            wallZ = srz.hit;
          }
        }
      }

      if (wallX) vel[0] = 0;
      if (wallZ) vel[2] = 0;

      const x0 = minCell(pos[0] - half[0]), x1 = maxCell(pos[0] + half[0]);
      const y0 = minCell(pos[1] - half[1]), y1 = maxCell(pos[1] + half[1]);
      const z0 = minCell(pos[2] - half[2]), z1 = maxCell(pos[2] + half[2]);
      for (let y = y0; y <= y1 && !inFluid; y++) {
        for (let z = z0; z <= z1 && !inFluid; z++) {
          for (let x = x0; x <= x1; x++) {
            if (state.queryCollisionCell(x, y, z).fluid) { inFluid = true; break; }
          }
        }
      }
    }

    if (!onGround && vel[1] <= 0 && this.overlapsSolid3D(state, [pos[0], pos[1] - 0.01, pos[2]], half)) {
      onGround = true;
    }
    return { onGround, inFluid };
  }

  integrate(state, inp, dt, speed, gravScale, jumpPressed, glideReq) {
    const half = [0.35, 0.9, 0.35];
    let ix = clamp(inp.moveX, -1, 1);
    let iz = clamp(inp.moveZ, -1, 1);
    const len = Math.hypot(ix, iz);
    if (len > 1) { ix /= len; iz /= len; }
    this.vx = ix * speed;
    this.vz = iz * speed;
    if (this.inFluid) {
      this.vy = jumpPressed ? 4.2 : Math.max(-3.5, this.vy - 6.0 * gravScale * dt);
    } else {
      if (this.jumpBufferTimer > 0 && this.coyoteTimer > 0) {
        this.vy = 8.8;
        this.onGround = false;
        this.coyoteTimer = 0;
        this.jumpBufferTimer = 0;
      }
      this.vy += -20.0 * gravScale * dt;
      if (glideReq && this.vy < -2.4) { this.vy = -2.4; this.gliding = true; }
      else this.gliding = false;
      this.vy = Math.max(this.vy, -48.0);
    }
    const pos = [this.x, this.y, this.z];
    const vel = [this.vx, this.vy, this.vz];
    const res = this.moveAndSlide3D(state, pos, half, vel, dt, 0.55);
    this.x = pos[0]; this.y = pos[1]; this.z = pos[2];
    this.vx = vel[0]; this.vy = vel[1]; this.vz = vel[2];
    this.onGround = res.onGround;
    this.inFluid = res.inFluid;
    this.onClimbable = false;
  }

  readDirection(keys, cmd) {
    const fwd = (keys.has("forward") ? 1 : 0) - (keys.has("back") ? 1 : 0);
    const strafe = (keys.has("right") ? 1 : 0) - (keys.has("left") ? 1 : 0);
    const sy = Math.sin(this.yaw);
    const cy = Math.cos(this.yaw);
    cmd.moveX = fwd * sy + strafe * cy;
    cmd.moveZ = -fwd * cy + strafe * sy;
  }
}

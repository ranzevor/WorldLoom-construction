import { KinButtons, KinFlags } from "./wlst_codec.js";
import { Field, Relation } from "./world-state.js";

export const SKIN_EPS = 1e-4;

export function clamp(v, lo, hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

export function minCell(c) {
  return Math.floor(c + SKIN_EPS);
}

export function maxCell(c) {
  return Math.floor(c - SKIN_EPS);
}

// Local prediction mirrors the host kinematic layer. Input sequence numbers
// belong to the connection, so seeding a pose cannot reset them.
export class LocalKinematicPredictor {
  constructor() {
    this.reset();
  }

  reset() {
    this.inputSeq = 0;
    this.clientTick = 0;
    this.resetPose(0, 40, 0);
  }

  seedFromState(state) {
    // Seed initial local predictor coordinates from entity snapshot before first pose frame arrives
    if (!this.initialized && state.localActorId) {
      const local = state.getLocalActor();
      if (local && local[Field.POS_X] !== undefined) {
        this.resetPose(
          Number(local[Field.POS_X] ?? 0),
          Number(local[Field.POS_Y] ?? 40),
          state.is3d ? Number(local[Field.POS_Z] ?? 0) : 0
        );
        this.initialized = true;
      }
    }
  }

  resetPose(x, y, z) {
    this.x = x; this.y = y; this.z = z;
    this.vx = 0; this.vy = 0; this.vz = 0;
    this.yaw = 0; this.pitch = 0;
    this.onGround = false;
    this.inFluid = false;
    this.onClimbable = false;
    this.gliding = false;
    this.airJumpUsed = false;
    this.prevJumpHeld = false;
    this.wingTicks = 90;
    this.wingTicksMax = 90;
    this.grappleAnchor = null;
    this.coyoteTimer = 0;
    this.jumpBufferTimer = 0;
    this.stateFlags = 0;
    this.pendingInputs = [];
    this.renderOffX = 0;
    this.renderOffY = 0;
    this.renderOffZ = 0;
    this.initialized = false;
    this.lastAckedSeq = 0;
  }

  hasLocalMobilityGear(state) {
    let hasWings = false;
    let hasDoubleJump = false, hasSprint = state.is3d;
    if (state.localActorId) {
      const stacks = state.getInventoryStacks(state.localActorId);
      for (const s of stacks) {
        if (s.relationType !== Relation.EQUIPPED) continue;
        const eff = String(s.meta?.accessory_effect || "").toLowerCase();
        hasDoubleJump ||= eff === "double_jump";
        hasSprint ||= eff === "sprint";
        hasWings ||= eff==="wings";
      }
    }
    return { hasWings, hasDoubleJump, hasSprint };
  }

  stepOne(state, inp, dt) {
    const localActor = state.getLocalActor();
    if (localActor && localActor[Field.ALIVE] === false) {
      this.vx = 0; this.vy = 0; this.vz = 0;
      return;
    }
    const is3d = state.is3d;
    const hasSpatial = state.dimensions > 0 && state.chunks.size > 0;
    const gravScale = clamp(Number(state.authority.gravityScale ?? 1.0), 0.1, 4.0);
    const sprint = (inp.buttonsMask & KinButtons.SPRINT) !== 0;
    const jumpPressed = (inp.buttonsMask & KinButtons.JUMP) !== 0;
    const glideReq = (inp.buttonsMask & KinButtons.GLIDE) !== 0;
    const gear = this.hasLocalMobilityGear(state);
    const set = state.manifest?.catalog?.armor_sets?.find(row => row.set_id === localActor?.[Field.ARMOR_SET_BONUS]);
    const speed = 6.0 * (set?.bonus_speed_mult ?? 1) * ((inp.buttonsMask & KinButtons.CROUCH)?0.42:sprint && gear.hasSprint ? 1.45 : 1.0);
    const jumpRising = jumpPressed && !this.prevJumpHeld;
    this.prevJumpHeld = jumpPressed;

    this.yaw = inp.yaw;
    this.pitch = inp.pitch;
    if (this.onGround) {
      this.coyoteTimer = 0.12;
      this.airJumpUsed = false;
      this.wingTicks = this.wingTicksMax;
    } else {
      this.coyoteTimer = Math.max(0, this.coyoteTimer - dt);
    }
    if (jumpPressed) this.jumpBufferTimer = 0.12;
    else this.jumpBufferTimer = Math.max(0, this.jumpBufferTimer - dt);

    if (!hasSpatial) {
      this.vx = clamp(inp.moveX, -1, 1) * speed;
      this.vy = clamp(inp.moveY, -1, 1) * speed;
      this.vz = is3d ? clamp(inp.moveZ, -1, 1) * speed : 0;
      this.x += this.vx * dt;
      this.y += this.vy * dt;
      this.z += this.vz * dt;
      this.onGround = true;
      return;
    }

    this.integrate(state, inp, dt, speed, gravScale, jumpPressed, glideReq, jumpRising, gear);
  }

  stepInput(state, keys, selectedSlot, dt) {
    let buttonsMask = 0;
    if (keys.has("crouch")) buttonsMask |= KinButtons.CROUCH;
    if (keys.has("jump")) buttonsMask |= KinButtons.JUMP;
    if (keys.has("sprint")) buttonsMask |= KinButtons.SPRINT;
    if (keys.has("glide")) buttonsMask |= KinButtons.GLIDE;
    if (keys.has("grapple")) buttonsMask |= KinButtons.GRAPPLE;

    this.inputSeq += 1;
    this.clientTick += 1;
    const cmd = {
      inputSeq: this.inputSeq,
      clientTick: this.clientTick,
      moveX: 0, moveY: 0, moveZ: 0,
      yaw: this.yaw,
      pitch: this.pitch,
      buttonsMask,
      selectedSlot,
    };
    this.readDirection(keys, cmd);
    this.recordAndPredict(state, cmd, dt);
    return cmd;
  }

  recordAndPredict(state, inp, dt) {
    this.stepOne(state, inp, dt);
    this.pendingInputs.push({ ...inp, dt });
    if (this.pendingInputs.length > 128) this.pendingInputs.shift();
  }

  reconcile(state, authPose, delegated = false) {
    this.inputSeq = Math.max(this.inputSeq, authPose.ackedInputSeq);
    if (delegated) {
      this.yaw = authPose.yaw;
      this.pitch = authPose.pitch;
    }
    const prevRenderX = this.x + this.renderOffX;
    const prevRenderY = this.y + this.renderOffY;
    const prevRenderZ = this.z + this.renderOffZ;

    this.lastAckedSeq = Math.max(this.lastAckedSeq, authPose.ackedInputSeq);
    while (this.pendingInputs.length > 0 && this.pendingInputs[0].inputSeq <= authPose.ackedInputSeq) {
      this.pendingInputs.shift();
    }

    this.x = authPose.x;
    this.y = authPose.y;
    this.z = state.is3d ? authPose.z : 0;
    this.vx = authPose.vx;
    this.vy = authPose.vy;
    this.vz = state.is3d ? authPose.vz : 0;
    this.stateFlags = authPose.stateFlags;
    this.onGround = (authPose.stateFlags & KinFlags.ON_GROUND) !== 0;
    this.inFluid = (authPose.stateFlags & KinFlags.IN_FLUID) !== 0;
    this.onClimbable = (authPose.stateFlags & KinFlags.ON_CLIMBABLE) !== 0;
    this.gliding = (authPose.stateFlags & KinFlags.GLIDING) !== 0;
    if (this.onGround) {
      this.airJumpUsed = false;
      this.wingTicks = this.wingTicksMax;
    } else {
      const localActor = state.getLocalActor();
      if (localActor && localActor[Field.WING_TICKS] !== undefined) {
        this.wingTicks = Number(localActor[Field.WING_TICKS]);
      }
    }

    for (const inp of this.pendingInputs) {
      this.stepOne(state, inp, inp.dt);
    }

    if (!this.initialized) {
      this.renderOffX = 0; this.renderOffY = 0; this.renderOffZ = 0;
      this.initialized = true;
      return;
    }

    const ex = prevRenderX - this.x;
    const ey = prevRenderY - this.y;
    const ez = prevRenderZ - this.z;
    const distSq = ex * ex + ey * ey + ez * ez;
    if (distSq > 36.0) {
      // Teleport / portal / respawn snap
      this.renderOffX = 0; this.renderOffY = 0; this.renderOffZ = 0;
    } else if (distSq > 1e-6) {
      this.renderOffX = ex;
      this.renderOffY = ey;
      this.renderOffZ = ez;
    }
  }

  decayVisualOffset(dt) {
    // Exponential visual smoothing lambda = 15.0 / s
    const factor = Math.exp(-15.0 * dt);
    this.renderOffX *= factor;
    this.renderOffY *= factor;
    this.renderOffZ *= factor;
    if (Math.abs(this.renderOffX) < 1e-4) this.renderOffX = 0;
    if (Math.abs(this.renderOffY) < 1e-4) this.renderOffY = 0;
    if (Math.abs(this.renderOffZ) < 1e-4) this.renderOffZ = 0;
  }

  visualPose() {
    return {
      x: this.x + this.renderOffX,
      y: this.y + this.renderOffY,
      z: this.z + this.renderOffZ,
      vx: this.vx,
      vy: this.vy,
      vz: this.vz,
      yaw: this.yaw,
      pitch: this.pitch,
      stateFlags: this.stateFlags,
      grappleAnchor: this.grappleAnchor,
    };
  }
}

(function () {
  if (window.__metulasXrRuntime) return;
  window.__metulasXrRuntime = true;

  var XR_W = 2048, XR_H = 1024;
  var lastPolledSeq = 0;

  function patchGl(proto) {
    if (!proto) return;
    if (!proto.makeXRCompatible) {
      proto.makeXRCompatible = function () { return Promise.resolve(); };
    }
  }
  patchGl(window.WebGLRenderingContext && WebGLRenderingContext.prototype);
  patchGl(window.WebGL2RenderingContext && WebGL2RenderingContext.prototype);

  // Live 73-float OpenXR pose pulled synchronously inside rAF via MetulasXR.pollPose() (zero IPC queue lag!)
  var P = new Float32Array(73);
  P[0] = -0.032; P[1] = 1.6; P[6] = 1; P[7] = -0.82; P[8] = 0.78; P[9] = 0.80; P[10] = -0.80;
  P[11] = 0.032; P[12] = 1.6; P[17] = 1; P[18] = -0.78; P[19] = 0.82; P[20] = 0.80; P[21] = -0.80;
  P[23] = 1.6; P[28] = 1;
  P[29] = 1; P[30] = -0.25; P[31] = 1.25; P[32] = -0.35; P[36] = 1; P[37] = -0.25; P[38] = 1.25; P[39] = -0.35; P[43] = 1;
  P[51] = 1; P[52] = 0.25; P[53] = 1.25; P[54] = -0.35; P[58] = 1; P[59] = 0.25; P[60] = 1.25; P[61] = -0.35; P[65] = 1;

  // Fast zero-allocation CSV float parser (no split() array/string GC pauses every frame!)
  function pullPose() {
    try {
      if (window.MetulasXR && window.MetulasXR.pollPose) {
        var csv = window.MetulasXR.pollPose();
        if (csv && csv.length > 20) {
          var len = csv.length, idx = 0, start = 0;
          for (var c = 0; c <= len && idx < 74; c++) {
            if (c === len || csv.charCodeAt(c) === 44) {
              var v = +csv.slice(start, c);
              if (idx === 0) {
                if (isFinite(v) && v > 0) lastPolledSeq = v | 0;
              } else if (isFinite(v)) {
                P[idx - 1] = v;
              }
              idx++;
              start = c + 1;
            }
          }
        }
      }
    } catch (e) {}
    return lastPolledSeq;
  }

  // Zero-stall WebGL state tracker: avoids gl.getParameter() GPU pipeline stalls every frame!
  function attachGlShadow(gl) {
    if (!gl || gl.__mShadow) return;
    var st = {
      fb: null, scOn: false, scX: 0, scY: 0, scW: XR_W, scH: XR_H,
      ccR: 0, ccG: 0, ccB: 0, ccA: 1,
      cmR: true, cmG: true, cmB: true, cmA: true
    };
    gl.__mShadow = st;
    var oBind = gl.bindFramebuffer.bind(gl);
    var oEn = gl.enable.bind(gl);
    var oDis = gl.disable.bind(gl);
    var oSc = gl.scissor.bind(gl);
    var oCc = gl.clearColor.bind(gl);
    var oCm = gl.colorMask.bind(gl);
    gl.__mOrig = { bind: oBind, en: oEn, dis: oDis, sc: oSc, cc: oCc, cm: oCm };
    gl.bindFramebuffer = function (t, f) { if (t === gl.FRAMEBUFFER || t === 0x8CA9) st.fb = f; return oBind(t, f); };
    gl.enable = function (cap) { if (cap === gl.SCISSOR_TEST) st.scOn = true; return oEn(cap); };
    gl.disable = function (cap) { if (cap === gl.SCISSOR_TEST) st.scOn = false; return oDis(cap); };
    gl.scissor = function (x, y, w, h) { st.scX = x; st.scY = y; st.scW = w; st.scH = h; return oSc(x, y, w, h); };
    gl.clearColor = function (r, g, b, a) { st.ccR = r; st.ccG = g; st.ccB = b; st.ccA = a; return oCc(r, g, b, a); };
    gl.colorMask = function (r, g, b, a) { st.cmR = !!r; st.cmG = !!g; st.cmB = !!b; st.cmA = !!a; return oCm(r, g, b, a); };
  }

  function normQuat(x, y, z, w) {
    var l = Math.hypot(x, y, z, w);
    if (!l || !isFinite(l)) return { x: 0, y: 0, z: 0, w: 1 };
    return { x: x / l, y: y / l, z: z / l, w: w / l };
  }

  function matFromQuatPos(q, p) {
    var m = new Float32Array(16);
    var x = q.x, y = q.y, z = q.z, w = q.w;
    var x2 = x + x, y2 = y + y, z2 = z + z;
    var xx = x * x2, xy = x * y2, xz = x * z2;
    var yy = y * y2, yz = y * z2, zz = z * z2;
    var wx = w * x2, wy = w * y2, wz = w * z2;
    m[0] = 1 - (yy + zz); m[1] = xy + wz; m[2] = xz - wy; m[3] = 0;
    m[4] = xy - wz; m[5] = 1 - (xx + zz); m[6] = yz + wx; m[7] = 0;
    m[8] = xz + wy; m[9] = yz - wx; m[10] = 1 - (xx + yy); m[11] = 0;
    m[12] = p.x; m[13] = p.y; m[14] = p.z; m[15] = 1;
    return m;
  }

  function mulQuat(a, b) {
    return normQuat(
      a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
      a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
      a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
      a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    );
  }

  function rotVec(q, v) {
    var qx = q.x, qy = q.y, qz = q.z, qw = q.w;
    var ix = qw * v.x + qy * v.z - qz * v.y;
    var iy = qw * v.y + qz * v.x - qx * v.z;
    var iz = qw * v.z + qx * v.y - qy * v.x;
    var iw = -qx * v.x - qy * v.y - qz * v.z;
    return {
      x: ix * qw + iw * -qx + iy * -qz - iz * -qy,
      y: iy * qw + iw * -qy + iz * -qx - ix * -qz,
      z: iz * qw + iw * -qz + ix * -qy - iy * -qx
    };
  }

  function projFromFov(l, r, u, d, near, far) {
    var tl = Math.tan(l), tr = Math.tan(r), tu = Math.tan(u), td = Math.tan(d);
    var w = tr - tl, h = tu - td;
    var m = new Float32Array(16);
    if (!w || !h) { m[0] = m[5] = m[10] = m[15] = 1; return m; }
    m[0] = 2 / w;
    m[5] = 2 / h;
    m[8] = (tr + tl) / w;
    m[9] = (tu + td) / h;
    if (far > near && isFinite(far)) {
      m[10] = -(far + near) / (far - near);
      m[14] = -(2 * far * near) / (far - near);
    } else {
      m[10] = -1;
      m[14] = -2 * near;
    }
    m[11] = -1;
    return m;
  }

  function makePoint(x, y, z, w) {
    if (window.DOMPointReadOnly) return new DOMPointReadOnly(x, y, z, w);
    return { x: x, y: y, z: z, w: w };
  }

  function XRRigidTransform(pos, ori) {
    var p = pos || { x: 0, y: 0, z: 0 };
    var q = ori ? normQuat(ori.x || 0, ori.y || 0, ori.z || 0, ori.w == null ? 1 : ori.w) : { x: 0, y: 0, z: 0, w: 1 };
    this.position = makePoint(p.x || 0, p.y || 0, p.z || 0, 1);
    this.orientation = makePoint(q.x, q.y, q.z, q.w);
    this.matrix = matFromQuatPos(q, this.position);
    this._inv = null;
  }
  Object.defineProperty(XRRigidTransform.prototype, 'inverse', {
    get: function () {
      if (!this._inv) {
        var q = this.orientation;
        var iq = { x: -q.x, y: -q.y, z: -q.z, w: q.w };
        var p = this.position;
        var ip = rotVec(iq, { x: -p.x, y: -p.y, z: -p.z });
        var inv = new XRRigidTransform(ip, iq);
        inv._inv = this;
        this._inv = inv;
      }
      return this._inv;
    }
  });

  function composePose(parentPos, parentQuat, childPos, childQuat) {
    var rp = rotVec(parentQuat, childPos);
    return {
      pos: { x: parentPos.x + rp.x, y: parentPos.y + rp.y, z: parentPos.z + rp.z },
      quat: mulQuat(parentQuat, childQuat)
    };
  }

  // Resolve ANY XRSpace (reference space, viewer, aim, grip) to world (OpenXR local-floor) {pos, quat}
  function worldPoseOf(space) {
    if (!space) return { pos: { x: 0, y: 0, z: 0 }, quat: { x: 0, y: 0, z: 0, w: 1 } };
    if (space._kind === 'aim' || space._kind === 'grip') {
      var off = space._hand === 0 ? 29 : 51;
      if (P[off] < 0.5) return null;
      var base = space._kind === 'aim' ? (off + 1) : (off + 8);
      return {
        pos: { x: P[base], y: P[base + 1], z: P[base + 2] },
        quat: normQuat(P[base + 3], P[base + 4], P[base + 5], P[base + 6])
      };
    }
    if (space._type === 'viewer') {
      var hp = { x: P[22], y: P[23], z: P[24] };
      var hq = normQuat(P[25], P[26], P[27], P[28]);
      return composePose(hp, hq, space._originPos || { x: 0, y: 0, z: 0 }, space._originQuat || { x: 0, y: 0, z: 0, w: 1 });
    }
    return {
      pos: space._originPos || { x: 0, y: 0, z: 0 },
      quat: space._originQuat || { x: 0, y: 0, z: 0, w: 1 }
    };
  }

  function relativeTransform(worldPos, worldQuat, baseSpace) {
    var bp = worldPoseOf(baseSpace);
    if (!bp) return null;
    var bq = bp.quat;
    var iq = { x: -bq.x, y: -bq.y, z: -bq.z, w: bq.w };
    var dp = { x: worldPos.x - bp.pos.x, y: worldPos.y - bp.pos.y, z: worldPos.z - bp.pos.z };
    return new XRRigidTransform(rotVec(iq, dp), mulQuat(iq, worldQuat));
  }

  function SimpleEmitter() { this._l = {}; }
  SimpleEmitter.prototype.addEventListener = function (t, fn) {
    if (!fn) return;
    (this._l[t] = this._l[t] || []).push(fn);
  };
  SimpleEmitter.prototype.removeEventListener = function (t, fn) {
    if (this._l[t]) this._l[t] = this._l[t].filter(function (f) { return f !== fn; });
  };
  SimpleEmitter.prototype.dispatchEvent = function (ev) {
    if (!ev || !ev.type) return true;
    var prop = this['on' + ev.type];
    if (typeof prop === 'function') { try { prop.call(this, ev); } catch (e) {} }
    var arr = this._l[ev.type];
    if (arr) arr.slice().forEach(function (fn) { try { fn.call(this, ev); } catch (e) {} }, this);
    return true;
  };

  function XRReferenceSpace(type, originPos, originQuat, sessionRef) {
    SimpleEmitter.call(this);
    this._type = type;
    this._session = sessionRef || null;
    this._originPos = originPos || { x: 0, y: 0, z: 0 };
    this._originQuat = originQuat || { x: 0, y: 0, z: 0, w: 1 };
    if (type === 'bounded-floor') {
      this.boundsGeometry = [
        makePoint(-1.5, 0, -1.5, 1), makePoint(1.5, 0, -1.5, 1),
        makePoint(1.5, 0, 1.5, 1), makePoint(-1.5, 0, 1.5, 1)
      ];
    }
  }
  XRReferenceSpace.prototype = Object.create(SimpleEmitter.prototype);
  XRReferenceSpace.prototype.getOffsetReferenceSpace = function (offset) {
    var op = offset && offset.position ? offset.position : { x: 0, y: 0, z: 0 };
    var oq = offset && offset.orientation ? offset.orientation : { x: 0, y: 0, z: 0, w: 1 };
    var c = composePose(this._originPos, this._originQuat, op, oq);
    return new XRReferenceSpace(this._type, c.pos, c.quat, this._session);
  };

  function XRWebGLLayer(session, gl, opts) {
    this._session = session;
    this._gl = gl;
    if (gl) attachGlShadow(gl);
    this._canvas = gl ? gl.canvas : null;
    this.framebuffer = null;
    this.antialias = opts && opts.antialias != null ? !!opts.antialias : true;
    this.ignoreDepthValues = opts && opts.ignoreDepthValues != null ? !!opts.ignoreDepthValues : false;
    this.fixedFoveation = 0;
  }
  Object.defineProperty(XRWebGLLayer.prototype, 'framebufferWidth', {
    get: function () { return this._session && this._session._immersive ? XR_W : (this._canvas ? this._canvas.width : XR_W); }
  });
  Object.defineProperty(XRWebGLLayer.prototype, 'framebufferHeight', {
    get: function () { return this._session && this._session._immersive ? XR_H : (this._canvas ? this._canvas.height : XR_H); }
  });
  XRWebGLLayer.prototype.getViewport = function (view) {
    var w = this.framebufferWidth, h = this.framebufferHeight;
    if (view && view.eye === 'left') return { x: 0, y: 0, width: w >> 1, height: h };
    if (view && view.eye === 'right') return { x: w >> 1, y: 0, width: w - (w >> 1), height: h };
    return { x: 0, y: 0, width: w, height: h };
  };
  XRWebGLLayer.getNativeFramebufferScaleFactor = function () { return 1.0; };

  function makeGamepad(handIdx) {
    var btns = [];
    for (var i = 0; i < 6; i++) btns.push({ pressed: false, touched: false, value: 0 });
    return {
      id: '', index: -1, connected: true, mapping: 'xr-standard',
      timestamp: performance.now(),
      axes: [0, 0, 0, 0],
      buttons: btns,
      hapticActuators: [],
      _hand: handIdx
    };
  }

  function makeInputSource(handIdx) {
    return {
      handedness: handIdx === 0 ? 'left' : 'right',
      targetRayMode: 'tracked-pointer',
      targetRaySpace: { _kind: 'aim', _hand: handIdx },
      gripSpace: { _kind: 'grip', _hand: handIdx },
      profiles: ['oculus-touch-v3', 'oculus-touch-v2', 'generic-trigger-squeeze-thumbstick'],
      gamepad: makeGamepad(handIdx),
      _prevTrig: false,
      _prevSqz: false
    };
  }

  var activeSession = null;

  function XRSession(mode) {
    SimpleEmitter.call(this);
    pullPose();
    this._mode = mode;
    this._ended = false;
    this._immersive = (mode === 'immersive-vr' || mode === 'immersive-ar');
    this.visibilityState = 'visible';
    this.environmentBlendMode = mode === 'immersive-ar' ? 'alpha-blend' : 'opaque';
    this.enabledFeatures = ['local-floor', 'local', 'bounded-floor', 'viewer'];
    this.renderState = { depthNear: 0.1, depthFar: 1000.0, baseLayer: null, inlineVerticalFieldOfView: Math.PI * 0.5 };
    this._inputs = [];
    this.inputSources = this._inputs;
    this._rafId = 0;
    this._rafMap = {};
    this._rafCbs = {};
    this._lastFrameTs = 0;
    this._origCanvas = null;
    this._origStyle = null;
    this._origW = 0;
    this._origH = 0;
    this._startedNative = false;
    this._spawnLocked = false;
    this._spawnX = 0;
    this._spawnY = 1.6;
    this._spawnZ = 0;
    this._spawnQuat = { x: 0, y: 0, z: 0, w: 1 };
    this._refSpaces = [];
  }
  XRSession.prototype = Object.create(SimpleEmitter.prototype);

  XRSession.prototype._promoteCanvas = function (layer) {
    if (!this._immersive || !layer || !layer._canvas) return;
    var c = layer._canvas;
    if (this._origCanvas !== c) {
      this._origCanvas = c;
      this._origStyle = c.getAttribute('style') || '';
      this._origW = c.width;
      this._origH = c.height;
    }
    c.style.cssText = 'position:fixed!important;left:0!important;top:0!important;width:100vw!important;height:100vh!important;z-index:2147483647!important;background:#000!important;display:block!important;margin:0!important;padding:0!important;';
    c.width = XR_W;
    c.height = XR_H;
    if (!this._startedNative) {
      this._startedNative = true;
      if (window !== window.top) {
        try { window.top.postMessage({ __metulasXrIframe: 'enter' }, '*'); } catch (e) {}
      }
      try { if (window.MetulasXR) window.MetulasXR.onSessionStart(this._mode); } catch (e) {}
      var self = this;
      setTimeout(function () {
        if (!self._ended && self._inputs.length === 0) {
          var added = [makeInputSource(0), makeInputSource(1)];
          self._inputs.push(added[0], added[1]);
          self.dispatchEvent({ type: 'inputsourceschange', session: self, added: added, removed: [] });
        }
      }, 20);
    }
  };

  XRSession.prototype.updateRenderState = function (st) {
    if (!st) return;
    if (st.depthNear != null) this.renderState.depthNear = st.depthNear;
    if (st.depthFar != null) this.renderState.depthFar = st.depthFar;
    if (st.inlineVerticalFieldOfView != null) this.renderState.inlineVerticalFieldOfView = st.inlineVerticalFieldOfView;
    if (st.baseLayer !== undefined) {
      this.renderState.baseLayer = st.baseLayer;
      if (st.baseLayer) this._promoteCanvas(st.baseLayer);
    }
  };

  XRSession.prototype._lockSpawnOrigin = function () {
    if (this._spawnLocked) return;
    this._spawnLocked = true;
    this._spawnX = P[22];
    this._spawnY = P[23];
    this._spawnZ = P[24];
    // Extract horizontal forward yaw from head quaternion so user spawns centered & facing straight forward!
    var hq = normQuat(P[25], P[26], P[27], P[28]);
    var fwd = rotVec(hq, { x: 0, y: 0, z: -1 });
    var yaw = Math.atan2(-fwd.x, -fwd.z);
    this._spawnQuat = { x: 0, y: Math.sin(yaw * 0.5), z: 0, w: Math.cos(yaw * 0.5) };
    // Update any reference spaces created before the first real OpenXR pose arrived
    for (var i = 0; i < this._refSpaces.length; i++) {
      var rs = this._refSpaces[i];
      if (rs._type === 'local') {
        rs._originPos = { x: this._spawnX, y: this._spawnY, z: this._spawnZ };
        rs._originQuat = this._spawnQuat;
      } else if (rs._type !== 'viewer') {
        rs._originPos = { x: this._spawnX, y: 0, z: this._spawnZ };
        rs._originQuat = this._spawnQuat;
      }
    }
  };

  XRSession.prototype.requestReferenceSpace = function (type) {
    var seq = pullPose();
    if (seq > 0 && !this._spawnLocked) this._lockSpawnOrigin();
    var rs;
    if (type === 'local') {
      rs = new XRReferenceSpace('local', { x: this._spawnX, y: this._spawnY, z: this._spawnZ }, this._spawnQuat, this);
    } else if (type === 'viewer') {
      rs = new XRReferenceSpace('viewer', { x: 0, y: 0, z: 0 }, { x: 0, y: 0, z: 0, w: 1 }, this);
    } else {
      rs = new XRReferenceSpace(type || 'local-floor', { x: this._spawnX, y: 0, z: this._spawnZ }, this._spawnQuat, this);
    }
    this._refSpaces.push(rs);
    return Promise.resolve(rs);
  };

  XRSession.prototype._syncInputs = function (frame) {
    for (var h = 0; h < this._inputs.length && h < 2; h++) {
      var off = h === 0 ? 29 : 51;
      var src = this._inputs[h];
      var gp = src.gamepad;
      var trig = P[off + 15] || 0, sqz = P[off + 16] || 0;
      var tx = P[off + 17] || 0, ty = P[off + 18] || 0;
      var b1 = P[off + 19] || 0, b2 = P[off + 20] || 0, stk = P[off + 21] || 0;
      gp.timestamp = performance.now();
      gp.axes[2] = tx;
      gp.axes[3] = -ty;
      gp.buttons[0].value = trig; gp.buttons[0].pressed = trig > 0.55; gp.buttons[0].touched = trig > 0.05;
      gp.buttons[1].value = sqz;  gp.buttons[1].pressed = sqz > 0.55;  gp.buttons[1].touched = sqz > 0.05;
      gp.buttons[3].value = stk;  gp.buttons[3].pressed = stk > 0.5;   gp.buttons[3].touched = stk > 0.5;
      gp.buttons[4].value = b1;   gp.buttons[4].pressed = b1 > 0.5;    gp.buttons[4].touched = b1 > 0.5;
      gp.buttons[5].value = b2;   gp.buttons[5].pressed = b2 > 0.5;    gp.buttons[5].touched = b2 > 0.5;

      var trigNow = gp.buttons[0].pressed;
      if (trigNow && !src._prevTrig) this.dispatchEvent({ type: 'selectstart', frame: frame, inputSource: src });
      else if (!trigNow && src._prevTrig) {
        this.dispatchEvent({ type: 'select', frame: frame, inputSource: src });
        this.dispatchEvent({ type: 'selectend', frame: frame, inputSource: src });
      }
      src._prevTrig = trigNow;

      var sqzNow = gp.buttons[1].pressed;
      if (sqzNow && !src._prevSqz) this.dispatchEvent({ type: 'squeezestart', frame: frame, inputSource: src });
      else if (!sqzNow && src._prevSqz) {
        this.dispatchEvent({ type: 'squeeze', frame: frame, inputSource: src });
        this.dispatchEvent({ type: 'squeezeend', frame: frame, inputSource: src });
      }
      src._prevSqz = sqzNow;
    }
  };

  XRSession.prototype._makeFrame = function () {
    var sess = this;
    var near = sess.renderState.depthNear || 0.1;
    var far = sess.renderState.depthFar || 1000.0;
    return {
      session: sess,
      getViewerPose: function (refSpace) {
        var hp = { x: P[22], y: P[23], z: P[24] };
        var hq = normQuat(P[25], P[26], P[27], P[28]);
        var headTr = relativeTransform(hp, hq, refSpace);
        if (!headTr) return null;
        var views = [];
        if (sess._immersive) {
          for (var e = 0; e < 2; e++) {
            var o = e * 11;
            var ep = { x: P[o], y: P[o + 1], z: P[o + 2] };
            var eq = normQuat(P[o + 3], P[o + 4], P[o + 5], P[o + 6]);
            views.push({
              eye: e === 0 ? 'left' : 'right',
              projectionMatrix: projFromFov(P[o + 7], P[o + 8], P[o + 9], P[o + 10], near, far),
              transform: relativeTransform(ep, eq, refSpace)
            });
          }
        } else {
          views.push({
            eye: 'none',
            projectionMatrix: projFromFov(-0.78, 0.78, 0.55, -0.55, near, far),
            transform: headTr
          });
        }
        return { transform: headTr, views: views, emulatedPosition: false };
      },
      getPose: function (space, baseSpace) {
        var sp = worldPoseOf(space);
        if (!sp) return null;
        var tr = relativeTransform(sp.pos, sp.quat, baseSpace);
        return tr ? { transform: tr, emulatedPosition: false } : null;
      }
    };
  };

  XRSession.prototype.requestAnimationFrame = function (cb) {
    if (this._ended) return 0;
    var self = this;
    var id = ++this._rafId;
    this._rafCbs[id] = cb;
    this._rafMap[id] = window.requestAnimationFrame(function (ts) {
      delete self._rafMap[id];
      delete self._rafCbs[id];
      if (self._ended) return;
      self._lastFrameTs = Date.now();
      var seq = pullPose();
      if (seq > 0 && !self._spawnLocked) self._lockSpawnOrigin();
      if (self._immersive && self._origCanvas && (self._origCanvas.width !== XR_W || self._origCanvas.height !== XR_H)) {
        self._origCanvas.width = XR_W;
        self._origCanvas.height = XR_H;
      }
      var frame = self._makeFrame();
      self._syncInputs(frame);
      try { cb(ts, frame); } catch (e) {}
      // Zero-stall 4x4 pose-seq tag stamp (uses JS shadow GL state: ZERO gl.getParameter() GPU stalls!)
      if (self._immersive && seq > 0 && self.renderState.baseLayer && self.renderState.baseLayer._gl) {
        try {
          var gl = self.renderState.baseLayer._gl;
          var sh = gl.__mShadow, og = gl.__mOrig;
          if (sh && og) {
            if (sh.fb) og.bind(gl.FRAMEBUFFER, null);
            if (!sh.scOn) og.en(gl.SCISSOR_TEST);
            og.sc(0, 0, 4, 4);
            og.cm(true, true, true, true);
            og.cc(((seq & 0x7F) * 2 + 1) / 255.0, (((seq >> 7) & 0x7F) * 2 + 1) / 255.0, 200.0 / 255.0, 1.0);
            gl.clear(gl.COLOR_BUFFER_BIT);
            og.cm(sh.cmR, sh.cmG, sh.cmB, sh.cmA);
            og.cc(sh.ccR, sh.ccG, sh.ccB, sh.ccA);
            og.sc(sh.scX, sh.scY, sh.scW, sh.scH);
            if (!sh.scOn) og.dis(gl.SCISSOR_TEST);
            if (sh.fb) og.bind(gl.FRAMEBUFFER, sh.fb);
          }
        } catch (e) {}
      }
      try { if (seq > 0 && window.MetulasXR && window.MetulasXR.onFrameDone) window.MetulasXR.onFrameDone(seq); } catch (e) {}
    });
    return id;
  };

  XRSession.prototype.cancelAnimationFrame = function (id) {
    if (this._rafMap[id] != null) {
      window.cancelAnimationFrame(this._rafMap[id]);
      delete this._rafMap[id];
    }
    delete this._rafCbs[id];
  };

  XRSession.prototype._wake = function () {
    if (this._ended) return;
    if (this._immersive && this._origCanvas) {
      this._origCanvas.width = XR_W;
      this._origCanvas.height = XR_H;
    }
    // If Chromium dropped a pending rAF while the offscreen WebView was paused, re-schedule it immediately!
    var keys = Object.keys(this._rafCbs);
    if (keys.length > 0 && (Date.now() - this._lastFrameTs) > 250) {
      var self = this;
      keys.forEach(function (k) {
        var cb = self._rafCbs[k];
        if (!cb) return;
        try { window.cancelAnimationFrame(self._rafMap[k]); } catch (e) {}
        delete self._rafMap[k];
        delete self._rafCbs[k];
        self.requestAnimationFrame(cb);
      });
    }
  };

  XRSession.prototype.end = function () {
    if (this._ended) return Promise.resolve();
    this._ended = true;
    for (var k in this._rafMap) window.cancelAnimationFrame(this._rafMap[k]);
    this._rafMap = {};
    this._rafCbs = {};
    if (this._origCanvas) {
      this._origCanvas.setAttribute('style', this._origStyle || '');
      if (this._origW > 0 && this._origH > 0) {
        this._origCanvas.width = this._origW;
        this._origCanvas.height = this._origH;
      }
      this._origCanvas = null;
    }
    if (activeSession === this) activeSession = null;
    if (this._startedNative) {
      this._startedNative = false;
      if (window !== window.top) {
        try { window.top.postMessage({ __metulasXrIframe: 'exit' }, '*'); } catch (e) {}
      }
      try { if (window.MetulasXR) window.MetulasXR.onSessionEnd(); } catch (e) {}
    }
    this.dispatchEvent({ type: 'end', session: this });
    try { window.dispatchEvent(new Event('resize')); } catch (e) {}
    return Promise.resolve();
  };

  window.XRRigidTransform = window.XRRigidTransform || XRRigidTransform;
  window.XRWebGLLayer = window.XRWebGLLayer || XRWebGLLayer;
  window.XRSession = window.XRSession || XRSession;
  window.XRReferenceSpace = window.XRReferenceSpace || XRReferenceSpace;

  var xrSystem = new SimpleEmitter();
  xrSystem.isSessionSupported = function (mode) {
    if (mode === 'immersive-vr' || mode === 'immersive-ar' || mode === 'inline') {
      try { if (window.MetulasXR) window.MetulasXR.markXr(); } catch (e) {}
      return Promise.resolve(true);
    }
    return Promise.resolve(false);
  };
  xrSystem.supportsSession = function (mode) {
    return xrSystem.isSessionSupported(mode).then(function (ok) {
      if (!ok) throw new DOMException('Unsupported mode', 'NotSupportedError');
    });
  };
  xrSystem.requestSession = function (mode) {
    if (mode !== 'immersive-vr' && mode !== 'immersive-ar' && mode !== 'inline') {
      return Promise.reject(new DOMException('Unsupported mode: ' + mode, 'NotSupportedError'));
    }
    if (activeSession && !activeSession._ended) {
      try { activeSession.end(); } catch (e) {}
    }
    var s = new XRSession(mode);
    activeSession = s;
    try { if (window.MetulasXR) window.MetulasXR.markXr(); } catch (e) {}
    return Promise.resolve(s);
  };

  try {
    Object.defineProperty(navigator, 'xr', { value: xrSystem, configurable: true });
  } catch (e) {
    try { navigator.xr = xrSystem; } catch (e2) {}
  }

  // Top-level iframe fullscreen promoter (so itch.io / HeyVR / Construct Arcade embedded iframes fill 2880x1440 stereo VR!)
  var promotedIframe = null, promotedIframeStyle = '';
  window.addEventListener('message', function (ev) {
    var d = ev && ev.data;
    if (!d) return;
    if (d.__metulasXrIframe === 'enter') {
      var frames = document.querySelectorAll('iframe');
      for (var i = 0; i < frames.length; i++) {
        if (frames[i].contentWindow === ev.source) {
          promotedIframe = frames[i];
          promotedIframeStyle = promotedIframe.getAttribute('style') || '';
          promotedIframe.style.cssText = 'position:fixed!important;left:0!important;top:0!important;width:100vw!important;height:100vh!important;z-index:2147483647!important;border:0!important;background:#000!important;margin:0!important;padding:0!important;';
          break;
        }
      }
    } else if (d.__metulasXrIframe === 'exit') {
      if (promotedIframe) {
        promotedIframe.setAttribute('style', promotedIframeStyle);
        promotedIframe = null;
      }
    } else if (d.__metulasXrCmd === 'end') {
      if (activeSession && !activeSession._ended) activeSession.end();
    } else if (d.__metulasXrCmd === 'enter') {
      window.__metulasTryEnterVr();
    } else if (d.__metulasXrCmd === 'wake') {
      if (window.__metulasXrWake) window.__metulasXrWake();
    }
  });

  window.__metulasXrWake = function () {
    try {
      if (activeSession && !activeSession._ended) activeSession._wake();
      window.dispatchEvent(new Event('focus'));
      document.dispatchEvent(new Event('visibilitychange'));
      if (promotedIframe && promotedIframe.contentWindow) {
        promotedIframe.contentWindow.postMessage({ __metulasXrCmd: 'wake' }, '*');
      }
    } catch (e) {}
  };

  window.__metulasXrEnd = function () {
    if (activeSession && !activeSession._ended) activeSession.end();
    if (promotedIframe) {
      try { promotedIframe.contentWindow.postMessage({ __metulasXrCmd: 'end' }, '*'); } catch (e) {}
      promotedIframe.setAttribute('style', promotedIframeStyle);
      promotedIframe = null;
    }
  };

  window.__metulasTryEnterVr = function () {
    if (activeSession && !activeSession._ended) { activeSession.end(); return 'ended'; }
    var scene = document.querySelector('a-scene');
    if (scene && typeof scene.enterVR === 'function') { scene.enterVR(); return 'ok'; }
    var sels = ['#VRButton', '.a-enter-vr-button', '.webxr-button', '[data-vr-enter]', 'button[aria-label*="VR" i]', 'button[title*="VR" i]'];
    for (var i = 0; i < sels.length; i++) {
      var el = document.querySelector(sels[i]);
      if (el) { el.click(); return 'ok'; }
    }
    var btns = document.querySelectorAll('button, a');
    for (var j = 0; j < btns.length; j++) {
      var t = (btns[j].textContent || '').trim();
      if (/^(enter|start|play|launch|view)\s+(in\s+)?(vr|xr|webxr)$/i.test(t) || /^vr$/i.test(t)) {
        btns[j].click();
        return 'ok';
      }
    }
    // Forward into embedded game iframes (e.g. itch.io / HeyVR)
    var frames = document.querySelectorAll('iframe');
    if (frames.length > 0) {
      for (var k = 0; k < frames.length; k++) {
        try { frames[k].contentWindow.postMessage({ __metulasXrCmd: 'enter' }, '*'); } catch (e) {}
      }
      return 'ok';
    }
    return 'none';
  };

  var h = (location.hostname || '').toLowerCase();
  if (/moonrider|heyvr|constructarcade|sketchfab|immersive-web|webxr|viverse|spatial\.io|wonderlandengine|aframe\.io|threejs\.org|playcanvas|itch\.io|itch\.zone/.test(h)) {
    try { if (window.MetulasXR) window.MetulasXR.markXr(); } catch (e) {}
  }
})();

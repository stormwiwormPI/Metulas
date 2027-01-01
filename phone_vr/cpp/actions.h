// Buttons, sticks and hands as the game asks for them. Part of phone_xr.cpp.
#pragma once
// The controllers a game may know, best first; the first one it has buttons for is the one it gets.
static const char *const PROFILES[] = {"/interaction_profiles/oculus/touch_controller", "/interaction_profiles/meta/touch_controller_plus", "/interaction_profiles/facebook/touch_controller_pro",
    "/interaction_profiles/bytedance/pico4_controller", "/interaction_profiles/bytedance/pico_neo3_controller", "/interaction_profiles/valve/index_controller", "/interaction_profiles/htc/vive_focus3_controller",
    "/interaction_profiles/htc/vive_cosmos_controller", "/interaction_profiles/hp/mixed_reality_controller", "/interaction_profiles/microsoft/motion_controller", "/interaction_profiles/htc/vive_controller",
    "/interaction_profiles/oculus/go_controller", "/interaction_profiles/khr/simple_controller"};

API xrCreateActionSet_(XrInstance, const XrActionSetCreateInfo *ci, XrActionSet *out) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (!ci->actionSetName[0] || !ci->localizedActionSetName[0]) return XR_ERROR_NAME_INVALID;
    *out = (XrActionSet) new ActionSet{ci->actionSetName, ci->priority};
    return XR_SUCCESS;
}
API xrDestroyActionSet_(XrActionSet) { return XR_SUCCESS; }         // sets live as long as the game: a session may still look at them
API xrCreateAction_(XrActionSet s, const XrActionCreateInfo *ci, XrAction *out) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    auto *as = (ActionSet *) s;
    if (as->attached) return XR_ERROR_ACTIONSETS_ALREADY_ATTACHED;
    auto *a = new Action(); a->set = as; a->name = ci->actionName; a->type = ci->actionType;
    a->subs.assign(ci->subactionPaths, ci->subactionPaths + ci->countSubactionPaths);
    as->acts.push_back(a);
    *out = (XrAction) a;
    return XR_SUCCESS;
}
API xrDestroyAction_(XrAction) { return XR_SUCCESS; }
API xrSuggestInteractionProfileBindings_(XrInstance, const XrInteractionProfileSuggestedBinding *b) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    const std::string &n = str(b->interactionProfile);
    if (n.rfind("/interaction_profiles/", 0) != 0) return XR_ERROR_PATH_UNSUPPORTED;
    for (uint32_t i = 0; i < b->countSuggestedBindings; i++) if (((Action *) b->suggestedBindings[i].action)->set->attached) return XR_ERROR_ACTIONSETS_ALREADY_ATTACHED;
    std::set<Action *> fresh;
    for (uint32_t i = 0; i < b->countSuggestedBindings; i++) {
        auto *a = (Action *) b->suggestedBindings[i].action;
        if (fresh.insert(a).second) a->binds[b->interactionProfile].clear();
        a->binds[b->interactionProfile].push_back(b->suggestedBindings[i].binding);
    }
    return XR_SUCCESS;
}
API xrAttachSessionActionSets_(XrSession, const XrSessionActionSetsAttachInfo *i) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (!gSes->sets.empty()) return XR_ERROR_ACTIONSETS_ALREADY_ATTACHED;
    for (uint32_t k = 0; k < i->countActionSets; k++) { auto *s = (ActionSet *) i->actionSets[k]; s->attached = true; gSes->sets.push_back(s); }
    for (auto *n : PROFILES) {
        const XrPath p = path(n); size_t c = 0;
        for (auto *s : gSes->sets) for (auto *a : s->acts) { auto f = a->binds.find(p); if (f != a->binds.end()) c += f->second.size(); }
        if (!c) continue;
        gSes->profile = p;
        LOGI("controllers: %s, %zu bindings", n, c);
        XrEventDataInteractionProfileChanged e{XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED}; e.session = (XrSession) gSes; event(e);
        break;
    }
    return XR_SUCCESS;
}
API xrGetCurrentInteractionProfile_(XrSession, XrPath top, XrInteractionProfileState *s) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (gSes->sets.empty()) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    const std::string &n = str(top);
    s->interactionProfile = n == "/user/hand/left" || n == "/user/hand/right" ? gSes->profile : XR_NULL_PATH;
    return XR_SUCCESS;
}

/** What a control reads now; gIn.mx held. */
static void reads(const std::string &n, float &x, float &y) {
    x = y = 0;
    const int h = n.rfind("/user/hand/left", 0) == 0 ? 0 : n.rfind("/user/hand/right", 0) == 0 ? 1 : -1;
    const size_t at = n.find("/input/");
    if (h < 0 || at == std::string::npos) return;
    const std::string c = n.substr(at + 7);
    auto has = [&](const char *s) { return c.rfind(s, 0) == 0; };
    const int b = gIn.buttons;
    if (has("trigger")) x = gIn.trig[h];
    else if (has("squeeze")) x = gIn.grip[h];
    else if (has("select")) x = gIn.trig[h];
    else if (has("thumbstick") || has("trackpad") || has("joystick")) {
        const float sx = gIn.stick[h][0], sy = gIn.stick[h][1];
        if (c.find("/click") != std::string::npos) x = b & (h ? B_RS : B_LS) ? 1.f : 0.f;
        else if (c.find("/touch") != std::string::npos || c.find("/force") != std::string::npos) x = fabsf(sx) + fabsf(sy) > .02f || b & (h ? B_RS : B_LS) ? 1.f : 0.f;
        else if (c.size() > 2 && c.compare(c.size() - 2, 2, "/x") == 0) x = sx;
        else if (c.size() > 2 && c.compare(c.size() - 2, 2, "/y") == 0) x = sy;
        else if (c.find("/dpad") != std::string::npos) { const char d = c[c.find("dpad_") + 5]; x = d == 'u' ? sy > .5f : d == 'd' ? sy < -.5f : d == 'l' ? sx < -.5f : d == 'r' ? sx > .5f : 0.f; }
        else { x = sx; y = sy; }
    } else if (has("thumbrest")) x = 0;
    else if (has("a/")) x = b & (h ? B_A : B_X) ? 1.f : 0.f;            // Valve's controllers have an A and a B on each side
    else if (has("b/")) x = b & (h ? B_B : B_Y) ? 1.f : 0.f;
    else if (has("x/")) x = b & B_X ? 1.f : 0.f;
    else if (has("y/")) x = b & B_Y ? 1.f : 0.f;
    else if (has("menu")) x = b & B_MENU ? 1.f : 0.f;
}
API xrSyncActions_(XrSession, const XrActionsSyncInfo *si) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    if (!gSes->running) return XR_ERROR_SESSION_NOT_RUNNING;
    const bool see = gSes->state == XR_SESSION_STATE_FOCUSED;
    std::lock_guard<std::mutex> l2(gIn.mx);
    const XrTime now = nowNs();
    for (auto *s : gSes->sets) {
        bool on = false;
        for (uint32_t i = 0; i < si->countActiveActionSets; i++) on |= (ActionSet *) si->activeActionSets[i].actionSet == s;
        for (auto *a : s->acts) {
            Action::St n[3];
            if (see && on) for (XrPath p : a->binds[gSes->profile]) {
                const std::string &c = str(p);
                float x, y; reads(c, x, y);
                for (int k : {c.rfind("/user/hand/right", 0) == 0 ? 1 : 0, 2}) { n[k].on = true; if (x * x + y * y > n[k].x * n[k].x + n[k].y * n[k].y) { n[k].x = x; n[k].y = y; } }
            }
            for (int k = 0; k < 3; k++) {
                auto &o = a->st[k];
                const bool diff = a->type == XR_ACTION_TYPE_BOOLEAN_INPUT ? (o.x > .5f) != (n[k].x > .5f) : o.x != n[k].x || o.y != n[k].y;
                n[k].changed = o.on && n[k].on && diff; n[k].at = n[k].changed || !o.on ? now : o.at;
                o = n[k];
            }
        }
    }
    return see ? XR_SUCCESS : XR_SESSION_NOT_FOCUSED;
}
static const Action::St &state(const XrActionStateGetInfo *i) { const std::string &s = str(i->subactionPath); return ((Action *) i->action)->st[!i->subactionPath ? 2 : s.find("left") != std::string::npos ? 0 : 1]; }
#define STATE(T, E, V) std::lock_guard<std::recursive_mutex> lk(gMx); if (((Action *) i->action)->type != E) return XR_ERROR_ACTION_TYPE_MISMATCH; if (!((Action *) i->action)->set->attached) return XR_ERROR_ACTIONSET_NOT_ATTACHED; \
    const auto &s = state(i); o->isActive = s.on; o->currentState = V; o->changedSinceLastSync = s.changed; o->lastChangeTime = s.on ? s.at : 0; return XR_SUCCESS;
API xrGetActionStateBoolean_(XrSession, const XrActionStateGetInfo *i, XrActionStateBoolean *o) { STATE(bool, XR_ACTION_TYPE_BOOLEAN_INPUT, s.x > .5f ? XR_TRUE : XR_FALSE) }
API xrGetActionStateFloat_(XrSession, const XrActionStateGetInfo *i, XrActionStateFloat *o) { STATE(float, XR_ACTION_TYPE_FLOAT_INPUT, s.x) }
API xrGetActionStateVector2f_(XrSession, const XrActionStateGetInfo *i, XrActionStateVector2f *o) { STATE(vec, XR_ACTION_TYPE_VECTOR2F_INPUT, (XrVector2f{s.x, s.y})) }
API xrGetActionStatePose_(XrSession, const XrActionStateGetInfo *i, XrActionStatePose *o) { std::lock_guard<std::recursive_mutex> lk(gMx); o->isActive = state(i).on; return XR_SUCCESS; }
API xrEnumerateBoundSourcesForAction_(XrSession, const XrBoundSourcesForActionEnumerateInfo *i, uint32_t cap, uint32_t *n, XrPath *o) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    const auto &b = ((Action *) i->action)->binds[gSes->profile];
    return list(cap, n, o, b.size(), [&](XrPath &p, uint32_t k) { p = b[k]; });
}
API xrGetInputSourceLocalizedName_(XrSession, const XrInputSourceLocalizedNameGetInfo *i, uint32_t cap, uint32_t *n, char *o) {
    std::lock_guard<std::recursive_mutex> lk(gMx);
    const std::string &s = str(i->sourcePath); std::string r = s.find("/left") != std::string::npos ? "Left " : "Right ";
    const size_t at = s.find("/input/");
    std::string c = at == std::string::npos ? "controller" : s.substr(at + 7);
    c = c.substr(0, c.find('/')); if (c.size() == 1) c[0] = toupper(c[0]);
    return text(cap, n, o, r + c);
}
API xrApplyHapticFeedback_(XrSession, const XrHapticActionInfo *i, const XrHapticBaseHeader *h) {
    if (h->type != XR_TYPE_HAPTIC_VIBRATION || !gView || !gBuzz) return XR_SUCCESS;
    auto *v = (const XrHapticVibration *) h; int hand; { std::lock_guard<std::recursive_mutex> lk(gMx); hand = str(i->subactionPath).find("left") != std::string::npos ? 0 : 1; }
    Env e; if (e.e) { e.e->CallVoidMethod(gView, gBuzz, (jint) hand, (jfloat) v->amplitude, (jlong) (v->duration < 0 ? 20 : v->duration / 1000000)); e.bad(); }
    return XR_SUCCESS;
}
API xrStopHapticFeedback_(XrSession, const XrHapticActionInfo *) { return XR_SUCCESS; }

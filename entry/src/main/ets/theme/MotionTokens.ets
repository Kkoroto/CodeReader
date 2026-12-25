import curves from '@ohos.curves';

/**
 * Centralized Motion Design Tokens for CodeReader (HarmonyOS API 12+).
 *
 * Duration Policy:
 * - Local short animations (search bar, folder/outline/license expand, menus, pills, toasts): >= 200 ms
 * - Global transitions (hierarchy navigation, project/welcome switch, modals, drawers, sheets): >= 300 ms
 *
 * Curve Policy:
 * - Spatial motion uses physical interpolating springs (zero jarring overshoot, interruptible, velocity-preserving):
 *   - GLOBAL_SPRING_CURVE: stiffness=228, damping=30 (zeta=0.993, settling ~380-440 ms >= 300 ms)
 *   - MODAL_SPRING_CURVE : stiffness=260, damping=30 (zeta=0.930, settling ~350-400 ms >= 300 ms)
 *   - LOCAL_SPRING_CURVE : stiffness=342, damping=37 (zeta=1.000, settling ~280-340 ms >= 200 ms)
 * - Opacity / scrim fades use Curve.Friction (cubic-bezier(0.2, 0.0, 0.2, 1.0)) paired with spatial springs.
 */

export const DURATION_LOCAL_MS: number = 240;
export const DURATION_LOCAL_OPACITY_MS: number = 220;
export const DURATION_GLOBAL_MS: number = 360;
export const DURATION_GLOBAL_OPACITY_MS: number = 320;

export const GLOBAL_SPRING_CURVE: ICurve = curves.interpolatingSpring(0, 1, 228, 30);
export const MODAL_SPRING_CURVE: ICurve = curves.interpolatingSpring(0, 1, 260, 30);
export const LOCAL_SPRING_CURVE: ICurve = curves.interpolatingSpring(0, 1, 342, 37);

export const LOCAL_STATE_ANIM: AnimateParam = {
  duration: DURATION_LOCAL_MS,
  curve: LOCAL_SPRING_CURVE
};

export const LOCAL_COLOR_ANIM: AnimateParam = {
  duration: DURATION_LOCAL_OPACITY_MS,
  curve: Curve.Friction
};

export const GLOBAL_STATE_ANIM: AnimateParam = {
  duration: DURATION_GLOBAL_MS,
  curve: GLOBAL_SPRING_CURVE
};

/**
 * Global Hierarchy Transition: entering a deeper level (e.g. Welcome -> Project Workspace).
 * Asymmetric slide + subtle opacity crossfade (>= 300 ms, spring curve).
 */
export function createHierarchyForwardTransition(): TransitionEffect {
  return TransitionEffect.asymmetric(
    TransitionEffect.translate({ x: '12%' })
      .animation({ duration: DURATION_GLOBAL_MS, curve: GLOBAL_SPRING_CURVE })
      .combine(
        TransitionEffect.OPACITY.animation({
          duration: DURATION_GLOBAL_OPACITY_MS,
          curve: Curve.Friction
        })
      ),
    TransitionEffect.translate({ x: '10%' })
      .animation({ duration: DURATION_GLOBAL_MS, curve: GLOBAL_SPRING_CURVE })
      .combine(
        TransitionEffect.OPACITY.animation({
          duration: DURATION_GLOBAL_OPACITY_MS,
          curve: Curve.Friction
        })
      )
  );
}

/**
 * Global Hierarchy Base Layer Transition (e.g. Welcome Hub behind/beside Project Workspace).
 */
export function createHierarchyBaseTransition(): TransitionEffect {
  return TransitionEffect.translate({ x: '-6%' })
    .animation({ duration: DURATION_GLOBAL_MS, curve: GLOBAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_GLOBAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Global Hierarchy Directional Tab Switch Transition (e.g. Welcome <-> Sandbox <-> About).
 * direction > 0 slides in from right; direction < 0 slides in from left.
 */
export function createDirectionalSubPageTransition(direction: number): TransitionEffect {
  const enterOffsetVp: number = direction >= 0 ? 28 : -28;
  const exitOffsetVp: number = direction >= 0 ? -20 : 20;
  return TransitionEffect.asymmetric(
    TransitionEffect.translate({ x: enterOffsetVp })
      .animation({ duration: DURATION_GLOBAL_MS, curve: GLOBAL_SPRING_CURVE })
      .combine(
        TransitionEffect.OPACITY.animation({
          duration: DURATION_GLOBAL_OPACITY_MS,
          curve: Curve.Friction
        })
      ),
    TransitionEffect.translate({ x: exitOffsetVp })
      .animation({ duration: DURATION_GLOBAL_MS, curve: GLOBAL_SPRING_CURVE })
      .combine(
        TransitionEffect.OPACITY.animation({
          duration: DURATION_GLOBAL_OPACITY_MS,
          curve: Curve.Friction
        })
      )
  );
}

/**
 * Global Single-File Modal / Fullscreen Sheet Hierarchy Transition (>= 300 ms).
 */
export function createModalPageTransition(): TransitionEffect {
  return TransitionEffect.translate({ y: '8%' })
    .animation({ duration: DURATION_GLOBAL_MS, curve: MODAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_GLOBAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Global Modal Container Shell (keeps container mounted during child exit transitions, >= 300 ms).
 */
export function createModalOverlayShellTransition(): TransitionEffect {
  return TransitionEffect.IDENTITY.animation({
    duration: DURATION_GLOBAL_MS,
    curve: Curve.Friction
  });
}

/**
 * Global Dimmed Scrim Transition (paired with Modal Cards / Drawers, >= 300 ms).
 */
export function createModalScrimTransition(): TransitionEffect {
  return TransitionEffect.OPACITY.animation({
    duration: DURATION_GLOBAL_OPACITY_MS,
    curve: Curve.Friction
  });
}

/**
 * Global Creation / Edit / Confirmation Dialog Card Transition (>= 300 ms, spring scale + vertical lift).
 */
export function createDialogCardTransition(): TransitionEffect {
  return TransitionEffect.asymmetric(
    TransitionEffect.scale({ x: 0.91, y: 0.91 })
      .animation({ duration: DURATION_GLOBAL_MS, curve: MODAL_SPRING_CURVE })
      .combine(
        TransitionEffect.translate({ y: 20 })
          .animation({ duration: DURATION_GLOBAL_MS, curve: MODAL_SPRING_CURVE })
      )
      .combine(
        TransitionEffect.OPACITY.animation({
          duration: DURATION_GLOBAL_OPACITY_MS,
          curve: Curve.Friction
        })
      ),
    TransitionEffect.scale({ x: 0.94, y: 0.94 })
      .animation({ duration: DURATION_GLOBAL_MS, curve: MODAL_SPRING_CURVE })
      .combine(
        TransitionEffect.translate({ y: 12 })
          .animation({ duration: DURATION_GLOBAL_MS, curve: MODAL_SPRING_CURVE })
      )
      .combine(
        TransitionEffect.OPACITY.animation({
          duration: DURATION_GLOBAL_OPACITY_MS,
          curve: Curve.Friction
        })
      )
  );
}

/**
 * Global Left Drawer / Sidebar Transition (>= 300 ms, spring slide from START edge).
 */
export function createLeftDrawerTransition(): TransitionEffect {
  return TransitionEffect.move(TransitionEdge.START)
    .animation({ duration: DURATION_GLOBAL_MS, curve: MODAL_SPRING_CURVE });
}

/**
 * Global Desktop Collapsible Sidebar Panel Transition (>= 300 ms).
 */
export function createDesktopSidebarTransition(): TransitionEffect {
  return TransitionEffect.move(TransitionEdge.START)
    .animation({ duration: DURATION_GLOBAL_MS, curve: GLOBAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_GLOBAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Global Bottom Sheet / Docked Panel Transition (e.g. References Panel, >= 300 ms).
 */
export function createBottomSheetTransition(): TransitionEffect {
  return TransitionEffect.move(TransitionEdge.BOTTOM)
    .animation({ duration: DURATION_GLOBAL_MS, curve: MODAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_GLOBAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local Search Bar Transition (Entrance #1 In-File Search Bar, >= 200 ms, spring drop from top-right).
 */
export function createSearchBarTransition(): TransitionEffect {
  return TransitionEffect.asymmetric(
    TransitionEffect.translate({ y: -18 })
      .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
      .combine(
        TransitionEffect.scale({ x: 0.96, y: 0.96, centerX: '100%', centerY: '0%' })
          .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
      )
      .combine(
        TransitionEffect.OPACITY.animation({
          duration: DURATION_LOCAL_OPACITY_MS,
          curve: Curve.Friction
        })
      ),
    TransitionEffect.translate({ y: -14 })
      .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
      .combine(
        TransitionEffect.scale({ x: 0.97, y: 0.97, centerX: '100%', centerY: '0%' })
          .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
      )
      .combine(
        TransitionEffect.OPACITY.animation({
          duration: DURATION_LOCAL_OPACITY_MS,
          curve: Curve.Friction
        })
      )
  );
}

/**
 * Local Sidebar Section / Search Panel Switch Transition (>= 200 ms, crisp horizontal glide + fade).
 */
export function createSidebarSectionTransition(): TransitionEffect {
  return TransitionEffect.translate({ x: 14 })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local Tree / Outline / Search-Group Child Row Expand/Collapse Transition (>= 200 ms).
 */
export function createTreeRowExpandTransition(): TransitionEffect {
  return TransitionEffect.translate({ y: -8 })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local Accordion / Dropdown Expand/Collapse Transition (License text, Subdir picker, >= 200 ms).
 */
export function createAccordionContentTransition(): TransitionEffect {
  return TransitionEffect.translate({ y: -10 })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local Floating Popover / Context Menu / History Dropdown Transition (>= 200 ms).
 */
export function createPopoverMenuTransition(): TransitionEffect {
  return TransitionEffect.scale({ x: 0.92, y: 0.90, centerX: '15%', centerY: '0%' })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.translate({ y: -8 })
        .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    )
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local Selection Pill / Floating Badge Transition (>= 200 ms).
 */
export function createFloatingPillTransition(): TransitionEffect {
  return TransitionEffect.scale({ x: 0.85, y: 0.85 })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.translate({ y: 6 })
        .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    )
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local Toast / Top Status Banner Transition (>= 200 ms).
 */
export function createToastTransition(): TransitionEffect {
  return TransitionEffect.translate({ y: 24 })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.scale({ x: 0.96, y: 0.96 })
        .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    )
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local Top Banner (External modified / Encoding warning / Search progress) Transition (>= 200 ms).
 */
export function createTopBannerTransition(): TransitionEffect {
  return TransitionEffect.translate({ y: -12 })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local Tab Creation / Close Transition (>= 200 ms).
 */
export function createTabItemTransition(): TransitionEffect {
  return TransitionEffect.translate({ x: -12 })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

/**
 * Local List Card Creation / Removal Transition (Project History / Sandbox Items, >= 200 ms).
 */
export function createListCardTransition(): TransitionEffect {
  return TransitionEffect.translate({ y: 10 })
    .animation({ duration: DURATION_LOCAL_MS, curve: LOCAL_SPRING_CURVE })
    .combine(
      TransitionEffect.OPACITY.animation({
        duration: DURATION_LOCAL_OPACITY_MS,
        curve: Curve.Friction
      })
    );
}

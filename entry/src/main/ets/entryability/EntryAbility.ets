import UIAbility from '@ohos.app.ability.UIAbility';
import AbilityConstant from '@ohos.app.ability.AbilityConstant';
import ConfigurationConstant from '@ohos.app.ability.ConfigurationConstant';
import { Configuration } from '@ohos.app.ability.Configuration';
import display from '@ohos.display';
import Want from '@ohos.app.ability.Want';
import window from '@ohos.window';
import { THEME_COLOR_MODE_KEY } from '../theme/ThemeTokens';
import {
  UI_KEY_SAFE_BOTTOM_VP,
  UI_KEY_SAFE_TOP_VP,
  WorkspaceStore
} from '../state/WorkspaceStore';

export default class EntryAbility extends UIAbility {
  private pxToVpSafe(px: number): number {
    if (px <= 0) {
      return 0;
    }
    try {
      const d: display.Display = display.getDefaultDisplaySync();
      if (d.densityPixels > 0) {
        return Math.ceil(px / d.densityPixels);
      }
    } catch (_e) {
      // Fallback below
    }
    return Math.ceil(px / 3.0);
  }

  private refreshWindowSafeAreas(mainWindow: window.Window): void {
    try {
      const sysArea: window.AvoidArea = mainWindow.getWindowAvoidArea(
        window.AvoidAreaType.TYPE_SYSTEM
      );
      const cutoutArea: window.AvoidArea = mainWindow.getWindowAvoidArea(
        window.AvoidAreaType.TYPE_CUTOUT
      );
      const navArea: window.AvoidArea = mainWindow.getWindowAvoidArea(
        window.AvoidAreaType.TYPE_NAVIGATION_INDICATOR
      );
      const topPx: number = Math.max(sysArea.topRect.height, cutoutArea.topRect.height);
      const bottomPx: number = navArea.bottomRect.height;
      AppStorage.setOrCreate<number>(UI_KEY_SAFE_TOP_VP, this.pxToVpSafe(topPx));
      AppStorage.setOrCreate<number>(UI_KEY_SAFE_BOTTOM_VP, this.pxToVpSafe(bottomPx));
    } catch (_e) {
      // Keep previous safe area values on unsupported window states
    }
  }

  onCreate(want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    const initialMode: number =
      this.context.config.colorMode ?? ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
    AppStorage.setOrCreate<number>(THEME_COLOR_MODE_KEY, initialMode);

    const incomingUri: string = want.uri ?? '';
    WorkspaceStore.getInstance().initialize(this.context, incomingUri);
  }

  onNewWant(want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    const incomingUri: string = want.uri ?? '';
    if (incomingUri.length > 0) {
      WorkspaceStore.getInstance().openSingleFileFromWant(incomingUri);
    }
  }

  onForeground(): void {
    WorkspaceStore.getInstance().checkActiveTabExternalChange();
  }

  onConfigurationUpdate(newConfig: Configuration): void {
    if (newConfig.colorMode !== undefined) {
      AppStorage.setOrCreate<number>(THEME_COLOR_MODE_KEY, newConfig.colorMode);
      WorkspaceStore.getInstance().syncSystemBarAppearance();
    }
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    windowStage.loadContent('pages/WorkspacePage', () => {
      windowStage.getMainWindow().then((mainWindow: window.Window) => {
        WorkspaceStore.getInstance().attachMainWindow(mainWindow);
        mainWindow.setWindowLayoutFullScreen(true).then(() => {
          this.refreshWindowSafeAreas(mainWindow);
          WorkspaceStore.getInstance().syncSystemBarAppearance();
        }).catch(() => {
          this.refreshWindowSafeAreas(mainWindow);
        });
        try {
          mainWindow.on('avoidAreaChange', (data: window.AvoidAreaOptions) => {
            if (
              data.type === window.AvoidAreaType.TYPE_SYSTEM ||
              data.type === window.AvoidAreaType.TYPE_CUTOUT ||
              data.type === window.AvoidAreaType.TYPE_NAVIGATION_INDICATOR
            ) {
              this.refreshWindowSafeAreas(mainWindow);
            }
          });
        } catch (_e) {
          // Ignore listener registration failure on constrained window modes
        }
      }).catch(() => {
        // Fallback: keep default non-fullscreen layout
      });
    });
  }
}

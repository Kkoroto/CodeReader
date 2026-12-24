import UIAbility from '@ohos.app.ability.UIAbility';
import AbilityConstant from '@ohos.app.ability.AbilityConstant';
import ConfigurationConstant from '@ohos.app.ability.ConfigurationConstant';
import { Configuration } from '@ohos.app.ability.Configuration';
import Want from '@ohos.app.ability.Want';
import window from '@ohos.window';
import { THEME_COLOR_MODE_KEY } from '../theme/ThemeTokens';
import { WorkspaceStore } from '../state/WorkspaceStore';

export default class EntryAbility extends UIAbility {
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
    }
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    windowStage.loadContent('pages/WorkspacePage');
  }
}

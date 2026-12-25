import {
  AuthInvalidRecoveryState,
  GitLargeImportPromptState,
  ImportProgressState,
  IndexFileStatItem,
  PendingDeleteConfirmState,
  ProjectDescriptor,
  ProjectsRegistryPayload,
  SandboxProjectStatItem,
  SandboxStatsModel,
  WorkspaceMode,
  ZipConflictPromptState,
  formatByteSize
} from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_PROJECT,
  UI_KEY_AUTH_INVALID,
  UI_KEY_GIT_LARGE_IMPORT_PROMPT,
  UI_KEY_IMPORT_PROGRESS,
  UI_KEY_MODE,
  UI_KEY_PENDING_DELETE,
  UI_KEY_REGISTRY,
  UI_KEY_SAFE_BOTTOM_VP,
  UI_KEY_SANDBOX_STATS,
  UI_KEY_ZIP_CONFLICT,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  createDialogCardTransition,
  createDirectionalSubPageTransition,
  createHierarchyBaseTransition,
  createListCardTransition,
  createModalOverlayShellTransition,
  createModalPageTransition,
  createModalScrimTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';
import { OpenSourceLicensesView } from './OpenSourceLicensesView';

@Component
export struct WelcomeAndSandboxView {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_MODE) mode: WorkspaceMode = 'WELCOME_IDLE';
  @StorageLink(UI_KEY_ACTIVE_PROJECT) activeProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_REGISTRY) registry: ProjectsRegistryPayload = {
    version: 1,
    lastActiveProjectId: '',
    projects: []
  };
  @StorageLink(UI_KEY_SANDBOX_STATS) sandboxStats: SandboxStatsModel = {
    totalProjectsBytes: 0,
    totalIndexesBytes: 0,
    sandboxProjects: [],
    indexFiles: []
  };
  @StorageLink(UI_KEY_AUTH_INVALID) authInvalid: AuthInvalidRecoveryState = {
    visible: false,
    projectId: '',
    displayName: '',
    externalUri: '',
    rootFsPath: '',
    reason: ''
  };
  @StorageLink(UI_KEY_SAFE_BOTTOM_VP) safeBottomVp: number = 0;
  @Prop isCompact: boolean = false;
  @State activeSubTab: number = 0; // 0 = Welcome & History, 1 = Sandbox Storage Management, 2 = About & Open-Source Licenses
  @State subTabTransitionDir: number = 1;
  @State openingPickerKind: string = ''; // '' | 'FOLDER' | 'ZIP'

  private switchSubTab(nextTab: number): void {
    if (this.activeSubTab === nextTab) {
      return;
    }
    this.subTabTransitionDir = nextTab > this.activeSubTab ? 1 : -1;
    this.activeSubTab = nextTab;
    if (nextTab === 1) {
      this.getStore().refreshSandboxStats();
    }
  }

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private formatTimestamp(epochMs: number): string {
    if (epochMs <= 0) {
      return '未知时间';
    }
    const d: Date = new Date(epochMs);
    const yyyy: number = d.getFullYear();
    const mm: string = (d.getMonth() + 1).toString().padStart(2, '0');
    const dd: string = d.getDate().toString().padStart(2, '0');
    const hh: string = d.getHours().toString().padStart(2, '0');
    const min: string = d.getMinutes().toString().padStart(2, '0');
    return `${yyyy}-${mm}-${dd} ${hh}:${min}`;
  }

  @Builder
  private buildAuthInvalidRecoveryCard() {
    Column({ space: 14 }) {
      Row({ space: 10 }) {
        SymbolGlyph($r('sys.symbol.warning'))
          .fontSize(26)
          .fontColor([this.getPalette().bannerWarnText])
        Text('外部授权已失效或目录不可访问')
          .fontSize(17)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
      }
      .width('100%')

      Text(`项目名称：${this.authInvalid.displayName}`)
        .fontSize(13)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.getPalette().textPrimary)
        .width('100%')

      Text(`原目录路径：${this.authInvalid.rootFsPath}`)
        .fontSize(12)
        .fontFamily('monospace')
        .fontColor(this.getPalette().textSecondary)
        .width('100%')
        .padding(10)
        .backgroundColor(this.getPalette().bgInput)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })

      Text(`失败原因：${this.authInvalid.reason}`)
        .fontSize(13)
        .fontColor(this.getPalette().bannerWarnText)
        .width('100%')

      Row({ space: 10 }) {
        Button('重新授权该目录')
          .layoutWeight(1)
          .height(40)
          .fontSize(13)
          .backgroundColor(this.getPalette().accentPrimary)
          .fontColor('#FFFFFF')
          .onClick(() => {
            this.getStore().reauthorizeInvalidProject();
          })

        Button('返回历史项目列表')
          .layoutWeight(1)
          .height(40)
          .fontSize(13)
          .backgroundColor(this.getPalette().bgCard)
          .fontColor(this.getPalette().textPrimary)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
          .onClick(() => {
            this.getStore().returnToWelcomeFromAuthInvalid();
          })
      }
      .width('100%')
      .padding({ top: 4 })
    }
    .width('100%')
    .constraintSize({ maxWidth: 560 })
    .padding(20)
    .backgroundColor(this.getPalette().bgCard)
    .border({ width: 1, color: this.getPalette().bannerWarnBorder, radius: 12 })
  }

  @Builder
  private buildActionCards() {
    if (this.isCompact) {
      Column({ space: 10 }) {
        this.buildOpenFolderCard();
        this.buildImportZipCard();
      }
      .width('100%')
    } else {
      Row({ space: 12 }) {
        Column() {
          this.buildOpenFolderCard();
        }
        .layoutWeight(1)

        Column() {
          this.buildImportZipCard();
        }
        .layoutWeight(1)
      }
      .width('100%')
    }
  }

  @Builder
  private buildOpenFolderCard() {
    Button({ type: ButtonType.Normal, stateEffect: true }) {
      Column({ space: 8 }) {
        Row({ space: 10 }) {
          SymbolGlyph($r('sys.symbol.folder_badge_plus'))
            .fontSize(24)
            .fontColor([this.getPalette().accentText])
          Text('打开项目文件夹')
            .fontSize(15)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
            .layoutWeight(1)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          if (this.openingPickerKind === 'FOLDER') {
            Text('打开中...')
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().accentText)
          }
        }
        .width('100%')

        Text(
          this.openingPickerKind === 'FOLDER'
            ? '正在唤起系统文件夹选择器，请稍候...'
            : (this.getStore().isPhoneDevice()
              ? '支持 < 500 MB 源码目录，将安全复制至应用私有沙箱'
              : '获取只读授权原地浏览，不复制不修改原文件')
        )
          .fontSize(12)
          .fontColor(
            this.openingPickerKind === 'FOLDER'
              ? this.getPalette().accentText
              : this.getPalette().textSecondary
          )
          .width('100%')
          .lineHeight(18)
      }
      .width('100%')
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
    .padding(16)
    .backgroundColor(
      this.openingPickerKind === 'FOLDER'
        ? this.getPalette().accentPrimarySubtle
        : this.getPalette().bgCard
    )
    .border({
      width: 1,
      color: this.openingPickerKind === 'FOLDER'
        ? this.getPalette().accentPrimary
        : this.getPalette().borderSubtle,
      radius: 10
    })
    .borderRadius(10)
    .onClick(() => {
      if (this.openingPickerKind.length > 0) {
        return;
      }
      this.openingPickerKind = 'FOLDER';
      this.getStore().pickAndOpenFolder().finally(() => {
        this.openingPickerKind = '';
      });
    })
  }

  @Builder
  private buildImportZipCard() {
    Button({ type: ButtonType.Normal, stateEffect: true }) {
      Column({ space: 8 }) {
        Row({ space: 10 }) {
          SymbolGlyph($r('sys.symbol.doc_zipper'))
            .fontSize(24)
            .fontColor([this.getPalette().badgeSandboxText])
          Text('导入 .zip 源码压缩包')
            .fontSize(15)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
            .layoutWeight(1)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          if (this.openingPickerKind === 'ZIP') {
            Text('打开中...')
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().accentText)
          }
        }
        .width('100%')

        Text(
          this.openingPickerKind === 'ZIP'
            ? '正在唤起系统文件选择器，请稍候...'
            : '仅支持未加密 .zip（手机解压上限 < 500 MB，PC/Pad < 2 GB）'
        )
          .fontSize(12)
          .fontColor(
            this.openingPickerKind === 'ZIP'
              ? this.getPalette().accentText
              : this.getPalette().textSecondary
          )
          .width('100%')
          .lineHeight(18)
      }
      .width('100%')
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
    .padding(16)
    .backgroundColor(
      this.openingPickerKind === 'ZIP'
        ? this.getPalette().accentPrimarySubtle
        : this.getPalette().bgCard
    )
    .border({
      width: 1,
      color: this.openingPickerKind === 'ZIP'
        ? this.getPalette().accentPrimary
        : this.getPalette().borderSubtle,
      radius: 10
    })
    .borderRadius(10)
    .onClick(() => {
      if (this.openingPickerKind.length > 0) {
        return;
      }
      this.openingPickerKind = 'ZIP';
      this.getStore().pickAndImportZip().finally(() => {
        this.openingPickerKind = '';
      });
    })
  }

  @Builder
  private buildHistoryList() {
    Column({ space: 8 }) {
      Row() {
        Text(`历史项目 (${this.registry.projects.length})`)
          .fontSize(14)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
        Blank()
        Text('严格物理只读 · 零网络访问')
          .fontSize(11)
          .fontColor(this.getPalette().textMuted)
      }
      .width('100%')
      .padding({ bottom: 2 })

      if (this.registry.projects.length === 0) {
        Column({ space: 6 }) {
          Text('暂无历史项目记录')
            .fontSize(13)
            .fontColor(this.getPalette().textSecondary)
          Text('请点击上方「打开项目文件夹」或「导入 .zip 源码压缩包」开始只读代码阅读。')
            .fontSize(12)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
        }
        .width('100%')
        .padding(24)
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })
      } else {
        ForEach(this.registry.projects, (proj: ProjectDescriptor) => {
          Row({ space: 10 }) {
            Column({ space: 6 }) {
              Row({ space: 8 }) {
                Text(proj.displayName)
                  .fontSize(14)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.getPalette().textPrimary)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                  .layoutWeight(1)

                Text(proj.sourceKind === 'IN_PLACE_AUTHORIZED' ? '本地授权目录' : '私有沙箱副本')
                  .fontSize(11)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(
                    proj.sourceKind === 'IN_PLACE_AUTHORIZED'
                      ? this.getPalette().badgeInPlaceText
                      : this.getPalette().badgeSandboxText
                  )
                  .padding({ left: 8, right: 8, top: 3, bottom: 3 })
                  .backgroundColor(
                    proj.sourceKind === 'IN_PLACE_AUTHORIZED'
                      ? this.getPalette().badgeInPlaceBg
                      : this.getPalette().badgeSandboxBg
                  )
                  .borderRadius(4)
              }
              .width('100%')

              Text(proj.rootFsPath)
                .fontSize(11)
                .fontFamily('monospace')
                .fontColor(this.getPalette().textMuted)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .width('100%')

              Row({ space: 8 }) {
                Text(`最近打开: ${this.formatTimestamp(proj.lastOpenedEpochMs)}`)
                  .fontSize(11)
                  .fontColor(this.getPalette().textSecondary)
                if (proj.sourceKind !== 'IN_PLACE_AUTHORIZED') {
                  Text('· 沙箱独立只读快照，原目录/原压缩包外部修改不会自动同步')
                    .fontSize(11)
                    .fontColor(this.getPalette().badgeSandboxText)
                    .layoutWeight(1)
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                }
              }
              .width('100%')
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)
            .onClick(() => {
              this.getStore().openExistingProject(proj);
            })

            Button('移除')
              .type(ButtonType.Normal)
              .height(28)
              .fontSize(11)
              .backgroundColor(this.getPalette().bgRailAndTabbar)
              .fontColor(this.getPalette().textSecondary)
              .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
              .onClick(() => {
                this.getStore().requestRemoveProjectHistory(proj);
              })
          }
          .width('100%')
          .padding(12)
          .backgroundColor(this.getPalette().bgCard)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
          .alignItems(VerticalAlign.Center)
          .transition(createListCardTransition())
        }, (proj: ProjectDescriptor) => `${proj.projectId}:${proj.lastOpenedEpochMs}:${proj.authValid}`)
      }
    }
    .width('100%')
  }

  @Builder
  private buildSandboxManagement() {
    Column({ space: 12 }) {
      // Overview bar
      Column({ space: 8 }) {
        Text('持久化私有沙箱空间概览')
          .fontSize(14)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .width('100%')

        Text(
          `沙箱项目副本共占用 ${formatByteSize(this.sandboxStats.totalProjectsBytes)}  |  ` +
          `符号索引数据库共占用 ${formatByteSize(this.sandboxStats.totalIndexesBytes)}`
        )
          .fontSize(12)
          .fontColor(this.getPalette().textSecondary)
          .width('100%')

        Row({ space: 8 }) {
          Button('一键清理全部失效历史缓存')
            .height(34)
            .fontSize(12)
            .backgroundColor(this.getPalette().bgRailAndTabbar)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
            .onClick(() => {
              this.getStore().requestClearOrphanCaches();
            })

          Button('刷新统计')
            .height(34)
            .fontSize(12)
            .backgroundColor(this.getPalette().bgRailAndTabbar)
            .fontColor(this.getPalette().accentText)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
            .onClick(() => {
              this.getStore().refreshSandboxStats();
            })
        }
        .width('100%')
      }
      .width('100%')
      .padding(14)
      .backgroundColor(this.getPalette().bgCard)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })

      // Sandbox project copies list
      Column({ space: 8 }) {
        Text(`沙箱项目副本 (${this.sandboxStats.sandboxProjects.length})`)
          .fontSize(13)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .width('100%')

        if (this.sandboxStats.sandboxProjects.length === 0) {
          Text('当前私有沙箱中暂无复制或解压的项目副本。')
            .fontSize(12)
            .fontColor(this.getPalette().textMuted)
            .width('100%')
            .padding(12)
            .backgroundColor(this.getPalette().bgCard)
            .borderRadius(8)
        } else {
          ForEach(this.sandboxStats.sandboxProjects, (item: SandboxProjectStatItem) => {
            Row({ space: 10 }) {
              Column({ space: 3 }) {
                Text(item.name)
                  .fontSize(13)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.getPalette().textPrimary)
                Text(`${formatByteSize(item.bytes)} · ${item.path}`)
                  .fontSize(11)
                  .fontColor(this.getPalette().textMuted)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
              }
              .layoutWeight(1)
              .alignItems(HorizontalAlign.Start)

              Button('删除副本')
                .height(30)
                .fontSize(11)
                .backgroundColor(this.getPalette().dangerAction)
                .fontColor('#FFFFFF')
                .onClick(() => {
                  this.getStore().requestDeleteSandboxCopy(item.name, item.bytes);
                })
            }
            .width('100%')
            .padding(12)
            .backgroundColor(this.getPalette().bgCard)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
            .transition(createListCardTransition())
          }, (item: SandboxProjectStatItem) => `${item.name}:${item.bytes}`)
        }
      }
      .width('100%')

      // Index database files list
      Column({ space: 8 }) {
        Text(`项目符号索引数据库 (${this.sandboxStats.indexFiles.length})`)
          .fontSize(13)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .width('100%')

        if (this.sandboxStats.indexFiles.length === 0) {
          Text('暂无已落盘的项目符号索引数据库（将在 M3/M4 索引阶段生成）。')
            .fontSize(12)
            .fontColor(this.getPalette().textMuted)
            .width('100%')
            .padding(12)
            .backgroundColor(this.getPalette().bgCard)
            .borderRadius(8)
        } else {
          ForEach(this.sandboxStats.indexFiles, (idxItem: IndexFileStatItem) => {
            Row({ space: 10 }) {
              Column({ space: 3 }) {
                Text(idxItem.fileName)
                  .fontSize(13)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(this.getPalette().textPrimary)
                Text(`项目ID: ${idxItem.projectId} · ${formatByteSize(idxItem.bytes)}`)
                  .fontSize(11)
                  .fontColor(this.getPalette().textMuted)
              }
              .layoutWeight(1)
              .alignItems(HorizontalAlign.Start)

              Button('清空索引')
                .height(30)
                .fontSize(11)
                .backgroundColor(this.getPalette().bgRailAndTabbar)
                .fontColor(this.getPalette().textPrimary)
                .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
                .onClick(() => {
                  this.getStore().requestClearProjectIndex(idxItem.projectId, idxItem.bytes);
                })
            }
            .width('100%')
            .padding(12)
            .backgroundColor(this.getPalette().bgCard)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
            .transition(createListCardTransition())
          }, (idxItem: IndexFileStatItem) => `${idxItem.projectId}:${idxItem.bytes}`)
        }
      }
      .width('100%')
    }
    .width('100%')
  }

  build() {
    Stack() {
      if (this.authInvalid.visible) {
        Column() {
          this.buildAuthInvalidRecoveryCard();
        }
        .width('100%')
        .height('100%')
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
        .padding(16)
        .backgroundColor(this.getPalette().bgCanvas)
        .transition(createModalPageTransition())
      } else {
        Scroll() {
          Column({ space: 16 }) {
            // Top header + return buttons when invoked from an active project
            if (this.isCompact) {
              Column({ space: 10 }) {
                Row({ space: 8 }) {
                  Column({ space: 2 }) {
                    Text('CodeReader')
                      .fontSize(20)
                      .fontWeight(FontWeight.Bold)
                      .fontColor(this.getPalette().textPrimary)
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                    Text('纯离线 · 双层物理只读 · 多语言源码阅读工作台')
                      .fontSize(11)
                      .fontColor(this.getPalette().textSecondary)
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                  }
                  .layoutWeight(1)
                  .alignItems(HorizontalAlign.Start)

                  Button({ type: ButtonType.Normal, stateEffect: true }) {
                    SymbolGlyph(
                      this.getPalette().isDark ? $r('sys.symbol.moon') : $r('sys.symbol.sun_max')
                    )
                      .fontSize(18)
                      .fontColor([
                        this.getPalette().isDark ? this.getPalette().accentText : '#D97706'
                      ])
                  }
                  .width(34)
                  .height(34)
                  .padding(0)
                  .backgroundColor(this.getPalette().bgCard)
                  .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                  .borderRadius(8)
                  .animation(LOCAL_COLOR_ANIM)
                  .onClick(() => {
                    this.getStore().toggleThemeColorMode();
                  })
                }
                .width('100%')
                .alignItems(VerticalAlign.Center)

                if (this.activeProject !== null && this.mode === 'PROJECT_ACTIVE') {
                  Row({ space: 8 }) {
                    Button({ type: ButtonType.Normal, stateEffect: true }) {
                      Text('关闭当前项目')
                        .fontSize(12)
                        .fontWeight(FontWeight.Medium)
                        .fontColor(this.getPalette().textPrimary)
                        .maxLines(1)
                    }
                    .layoutWeight(1)
                    .height(34)
                    .padding({ left: 10, right: 10 })
                    .backgroundColor(this.getPalette().bgCard)
                    .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                    .borderRadius(8)
                    .onClick(() => {
                      this.getStore().closeActiveProjectToWelcome();
                    })

                    Button({ type: ButtonType.Normal, stateEffect: true }) {
                      Row({ space: 4 }) {
                        SymbolGlyph($r('sys.symbol.arrow_left'))
                          .fontSize(14)
                          .fontColor(['#FFFFFF'])
                        Text('返回阅读区')
                          .fontSize(12)
                          .fontWeight(FontWeight.Medium)
                          .fontColor('#FFFFFF')
                          .maxLines(1)
                      }
                      .alignItems(VerticalAlign.Center)
                    }
                    .layoutWeight(1)
                    .height(34)
                    .padding({ left: 10, right: 12 })
                    .backgroundColor(this.getPalette().accentPrimary)
                    .borderRadius(8)
                    .onClick(() => {
                      const s: WorkspaceStore = this.getStore();
                      s.activeSidebarSection = 'EXPLORER';
                      s.setSandboxViewVisible(false);
                    })
                  }
                  .width('100%')
                }
              }
              .width('100%')
            } else {
              Row({ space: 12 }) {
                Column({ space: 2 }) {
                  Text('CodeReader')
                    .fontSize(22)
                    .fontWeight(FontWeight.Bold)
                    .fontColor(this.getPalette().textPrimary)
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                  Text('纯离线 · 双层物理只读 · 多语言源码阅读工作台')
                    .fontSize(12)
                    .fontColor(this.getPalette().textSecondary)
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                }
                .layoutWeight(1)
                .alignItems(HorizontalAlign.Start)

                Row({ space: 8 }) {
                  if (this.activeProject !== null && this.mode === 'PROJECT_ACTIVE') {
                    Button({ type: ButtonType.Normal, stateEffect: true }) {
                      Text('关闭当前项目')
                        .fontSize(12)
                        .fontWeight(FontWeight.Medium)
                        .fontColor(this.getPalette().textPrimary)
                        .maxLines(1)
                    }
                    .height(34)
                    .padding({ left: 12, right: 12 })
                    .backgroundColor(this.getPalette().bgCard)
                    .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                    .borderRadius(8)
                    .onClick(() => {
                      this.getStore().closeActiveProjectToWelcome();
                    })

                    Button({ type: ButtonType.Normal, stateEffect: true }) {
                      Row({ space: 4 }) {
                        SymbolGlyph($r('sys.symbol.arrow_left'))
                          .fontSize(14)
                          .fontColor(['#FFFFFF'])
                        Text('返回阅读区')
                          .fontSize(12)
                          .fontWeight(FontWeight.Medium)
                          .fontColor('#FFFFFF')
                          .maxLines(1)
                      }
                      .alignItems(VerticalAlign.Center)
                    }
                    .height(34)
                    .padding({ left: 10, right: 12 })
                    .backgroundColor(this.getPalette().accentPrimary)
                    .borderRadius(8)
                    .onClick(() => {
                      const s: WorkspaceStore = this.getStore();
                      s.activeSidebarSection = 'EXPLORER';
                      s.setSandboxViewVisible(false);
                    })
                  }

                  Button({ type: ButtonType.Normal, stateEffect: true }) {
                    SymbolGlyph(
                      this.getPalette().isDark ? $r('sys.symbol.moon') : $r('sys.symbol.sun_max')
                    )
                      .fontSize(18)
                      .fontColor([
                        this.getPalette().isDark ? this.getPalette().accentText : '#D97706'
                      ])
                  }
                  .width(34)
                  .height(34)
                  .padding(0)
                  .backgroundColor(this.getPalette().bgCard)
                  .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                  .borderRadius(8)
                  .animation(LOCAL_COLOR_ANIM)
                  .onClick(() => {
                    this.getStore().toggleThemeColorMode();
                  })
                }
              }
              .width('100%')
              .alignItems(VerticalAlign.Center)
            }

            // Sub-view switcher: Projects Hub vs Persistent Private Sandbox Storage vs About & Licenses
            Row({ space: this.isCompact ? 6 : 8 }) {
              Button(this.isCompact ? '项目与历史' : '打开项目与历史列表')
                .type(ButtonType.Normal)
                .height(36)
                .fontSize(this.isCompact ? 11 : 12)
                .padding({ left: 6, right: 6 })
                .layoutWeight(1)
                .backgroundColor(
                  this.activeSubTab === 0
                    ? this.getPalette().accentPrimary
                    : this.getPalette().bgCard
                )
                .fontColor(this.activeSubTab === 0 ? '#FFFFFF' : this.getPalette().textPrimary)
                .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                .borderRadius(8)
                .animation(LOCAL_COLOR_ANIM)
                .onClick(() => {
                  this.switchSubTab(0);
                })

              Button(this.isCompact ? '沙箱存储管理' : '持久化私有沙箱存储管理')
                .type(ButtonType.Normal)
                .height(36)
                .fontSize(this.isCompact ? 11 : 12)
                .padding({ left: 6, right: 6 })
                .layoutWeight(1)
                .backgroundColor(
                  this.activeSubTab === 1
                    ? this.getPalette().accentPrimary
                    : this.getPalette().bgCard
                )
                .fontColor(this.activeSubTab === 1 ? '#FFFFFF' : this.getPalette().textPrimary)
                .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                .borderRadius(8)
                .animation(LOCAL_COLOR_ANIM)
                .onClick(() => {
                  this.switchSubTab(1);
                })

              Button('关于与开源许可')
                .type(ButtonType.Normal)
                .height(36)
                .fontSize(this.isCompact ? 11 : 12)
                .padding({ left: 6, right: 6 })
                .layoutWeight(1)
                .backgroundColor(
                  this.activeSubTab === 2
                    ? this.getPalette().accentPrimary
                    : this.getPalette().bgCard
                )
                .fontColor(this.activeSubTab === 2 ? '#FFFFFF' : this.getPalette().textPrimary)
                .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                .borderRadius(8)
                .animation(LOCAL_COLOR_ANIM)
                .onClick(() => {
                  this.switchSubTab(2);
                })
            }
            .width('100%')

            Stack({ alignContent: Alignment.TopStart }) {
              if (this.activeSubTab === 0) {
                Column({ space: 16 }) {
                  this.buildActionCards();
                  this.buildHistoryList();
                }
                .width('100%')
                .transition(createDirectionalSubPageTransition(this.subTabTransitionDir))
              } else if (this.activeSubTab === 1) {
                Column() {
                  this.buildSandboxManagement();
                }
                .width('100%')
                .transition(createDirectionalSubPageTransition(this.subTabTransitionDir))
              } else {
                Column() {
                  OpenSourceLicensesView();
                }
                .width('100%')
                .transition(createDirectionalSubPageTransition(this.subTabTransitionDir))
              }
            }
            .width('100%')
          }
          .width('100%')
          .constraintSize({ maxWidth: 880 })
          .padding({
            left: this.isCompact ? 14 : 24,
            right: this.isCompact ? 14 : 24,
            top: this.isCompact ? 14 : 24,
            bottom: (this.isCompact ? 14 : 24) + this.safeBottomVp
          })
        }
        .width('100%')
        .height('100%')
        .align(Alignment.Top)
        .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
        .backgroundColor(this.getPalette().bgCanvas)
        .transition(createHierarchyBaseTransition())
      }
    }
    .width('100%')
    .height('100%')
    .clip(true)
  }
}

@Component
export struct WorkspaceModalsOverlay {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_IMPORT_PROGRESS) importProgress: ImportProgressState = {
    visible: false,
    taskId: '',
    title: '',
    phase: 'SCANNING',
    filesDone: 0,
    filesTotal: 0,
    bytesDone: 0,
    bytesTotal: 0,
    maxBytesLimit: 0,
    currentFile: ''
  };
  @StorageLink(UI_KEY_ZIP_CONFLICT) zipConflict: ZipConflictPromptState = {
    visible: false,
    tempZipPath: '',
    baseProjectName: '',
    suggestedRename: '',
    maxBytesLimit: 0
  };
  @StorageLink(UI_KEY_PENDING_DELETE) pendingDeleteConfirm: PendingDeleteConfirmState = {
    visible: false,
    confirmKind: 'PROJECT_HISTORY',
    projectId: '',
    displayName: '',
    sourceKind: 'IN_PLACE_AUTHORIZED',
    sandboxFolderName: '',
    bytes: 0
  };
  @StorageLink(UI_KEY_GIT_LARGE_IMPORT_PROMPT) gitLargeImportPrompt: GitLargeImportPromptState = {
    visible: false,
    projectName: '',
    dotGitBytes: 0,
    dotGitFiles: 0,
    bodyCopyRunning: false,
    bodyCopyDone: false,
    bodyFilesDone: 0,
    bodyFilesTotal: 0,
    bodyBytesDone: 0,
    bodyBytesTotal: 0,
    bodyCurrentFile: ''
  };

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private computeProgressPercent(): number {
    if (this.importProgress.bytesTotal > 0) {
      return Math.min(
        100,
        Math.round((this.importProgress.bytesDone * 100) / this.importProgress.bytesTotal)
      );
    }
    if (this.importProgress.filesTotal > 0) {
      return Math.min(
        100,
        Math.round((this.importProgress.filesDone * 100) / this.importProgress.filesTotal)
      );
    }
    return 0;
  }

  private computeLargeGitBodyProgressPercent(): number {
    if (this.gitLargeImportPrompt.bodyCopyDone) {
      return 100;
    }
    if (this.gitLargeImportPrompt.bodyBytesTotal > 0) {
      return Math.min(
        100,
        Math.round(
          (this.gitLargeImportPrompt.bodyBytesDone * 100) /
            this.gitLargeImportPrompt.bodyBytesTotal
        )
      );
    }
    if (this.gitLargeImportPrompt.bodyFilesTotal > 0) {
      return Math.min(
        100,
        Math.round(
          (this.gitLargeImportPrompt.bodyFilesDone * 100) /
            this.gitLargeImportPrompt.bodyFilesTotal
        )
      );
    }
    return 0;
  }

  build() {
    if (
      this.importProgress.visible ||
      this.gitLargeImportPrompt.visible ||
      this.zipConflict.visible ||
      this.pendingDeleteConfirm.visible
    ) {
      Stack() {
        // 1. Import Progress Modal (Creation / Import Transition >= 300ms)
        if (this.importProgress.visible) {
          Stack({ alignContent: Alignment.Center }) {
            Column()
              .width('100%')
              .height('100%')
              .backgroundColor('#88000000')
              .transition(createModalScrimTransition())

            Column({ space: 12 }) {
              Text(this.importProgress.title)
                .fontSize(15)
                .fontWeight(FontWeight.Bold)
                .fontColor(this.getPalette().textPrimary)
                .width('100%')

              Progress({
                value: this.computeProgressPercent(),
                total: 100,
                type: ProgressType.Linear
              })
                .width('100%')
                .height(6)
                .color(this.getPalette().accentPrimary)

              Row() {
                Text(
                  `文件: ${this.importProgress.filesDone} / ${this.importProgress.filesTotal}`
                )
                  .fontSize(12)
                  .fontColor(this.getPalette().textSecondary)
                Blank()
                Text(
                  `${formatByteSize(this.importProgress.bytesDone)} / 上限 ${formatByteSize(this.importProgress.maxBytesLimit)}`
                )
                  .fontSize(12)
                  .fontColor(this.getPalette().textSecondary)
              }
              .width('100%')

              Text(
                this.importProgress.currentFile.length > 0
                  ? `当前: ${this.importProgress.currentFile}`
                  : `阶段: ${this.importProgress.phase}`
              )
                .fontSize(11)
                .fontFamily('monospace')
                .fontColor(this.getPalette().textMuted)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .width('100%')

              Button('取消导入')
                .type(ButtonType.Normal)
                .width('100%')
                .height(38)
                .fontSize(13)
                .backgroundColor(this.getPalette().dangerAction)
                .fontColor('#FFFFFF')
                .borderRadius(8)
                .onClick(() => {
                  this.getStore().cancelCurrentImport();
                })
            }
            .width('90%')
            .constraintSize({ maxWidth: 420 })
            .padding(18)
            .backgroundColor(this.getPalette().bgOverlayMenu)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 12 })
            .shadow({ radius: 20, color: '#55000000', offsetY: 6 })
            .transition(createDialogCardTransition())
          }
          .width('100%')
          .height('100%')
          .transition(createModalOverlayShellTransition())
        }

        // 2. .zip Same-Name Conflict 3-Way Choice Dialog (Creation Transition >= 300ms)
        if (this.zipConflict.visible) {
          Stack({ alignContent: Alignment.Center }) {
            Column()
              .width('100%')
              .height('100%')
              .backgroundColor('#88000000')
              .transition(createModalScrimTransition())

            Column({ space: 12 }) {
              Text('沙箱中已存在同名项目')
                .fontSize(16)
                .fontWeight(FontWeight.Bold)
                .fontColor(this.getPalette().textPrimary)
                .width('100%')

              Text(
                `私有沙箱目录中已存在名为「${this.zipConflict.baseProjectName}」的项目副本，请选择处理方式：`
              )
                .fontSize(13)
                .fontColor(this.getPalette().textSecondary)
                .width('100%')
                .lineHeight(19)

              Button('1. 直接打开已有项目（不重新解压）')
                .type(ButtonType.Normal)
                .width('100%')
                .height(40)
                .fontSize(13)
                .backgroundColor(this.getPalette().accentPrimary)
                .fontColor('#FFFFFF')
                .borderRadius(8)
                .onClick(() => {
                  this.getStore().resolveZipConflictOpenExisting();
                })

              Button('2. 覆盖已有项目（新包完整校验成功后原子替换）')
                .type(ButtonType.Normal)
                .width('100%')
                .height(40)
                .fontSize(13)
                .backgroundColor(this.getPalette().bgCard)
                .fontColor(this.getPalette().bannerWarnText)
                .border({ width: 1, color: this.getPalette().bannerWarnBorder, radius: 8 })
                .borderRadius(8)
                .onClick(() => {
                  this.getStore().resolveZipConflictOverwrite();
                })

              Button(`3. 重命名并存（保存为 ${this.zipConflict.suggestedRename}）`)
                .type(ButtonType.Normal)
                .width('100%')
                .height(40)
                .fontSize(13)
                .backgroundColor(this.getPalette().bgCard)
                .fontColor(this.getPalette().textPrimary)
                .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                .borderRadius(8)
                .onClick(() => {
                  this.getStore().resolveZipConflictRename();
                })

              Button('取消')
                .type(ButtonType.Normal)
                .width('100%')
                .height(36)
                .fontSize(13)
                .backgroundColor(this.getPalette().bgRailAndTabbar)
                .fontColor(this.getPalette().textSecondary)
                .borderRadius(8)
                .onClick(() => {
                  this.getStore().cancelZipConflict();
                })
            }
            .width('90%')
            .constraintSize({ maxWidth: 440 })
            .padding(18)
            .backgroundColor(this.getPalette().bgOverlayMenu)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 12 })
            .shadow({ radius: 20, color: '#55000000', offsetY: 6 })
            .transition(createDialogCardTransition())
          }
          .width('100%')
          .height('100%')
          .transition(createModalOverlayShellTransition())
        }

        // 3. Differentiated Safe Delete Confirmation Dialog (Edit / Management Transition >= 300ms)
        if (this.pendingDeleteConfirm.visible) {
          Stack({ alignContent: Alignment.Center }) {
            Column()
              .width('100%')
              .height('100%')
              .backgroundColor('#88000000')
              .transition(createModalScrimTransition())

            Column({ space: 12 }) {
              Text(
                this.pendingDeleteConfirm.confirmKind === 'CLEAR_INDEX'
                  ? '确认清空项目索引缓存？'
                  : this.pendingDeleteConfirm.confirmKind === 'ORPHAN_CACHE'
                    ? '确认清理失效历史缓存？'
                    : '确认移除项目？'
              )
                .fontSize(16)
                .fontWeight(FontWeight.Bold)
                .fontColor(this.getPalette().textPrimary)
                .width('100%')

              Text(this.buildDeleteConfirmDetail())
                .fontSize(13)
                .fontColor(this.getPalette().textSecondary)
                .width('100%')
                .lineHeight(20)

              Row({ space: 10 }) {
                Button('取消')
                  .type(ButtonType.Normal)
                  .layoutWeight(1)
                  .height(38)
                  .fontSize(13)
                  .backgroundColor(this.getPalette().bgRailAndTabbar)
                  .fontColor(this.getPalette().textPrimary)
                  .borderRadius(8)
                  .onClick(() => {
                    this.getStore().cancelPendingDelete();
                  })

                Button('确认执行')
                  .type(ButtonType.Normal)
                  .layoutWeight(1)
                  .height(38)
                  .fontSize(13)
                  .backgroundColor(
                    this.pendingDeleteConfirm.sourceKind === 'IN_PLACE_AUTHORIZED' &&
                    this.pendingDeleteConfirm.confirmKind === 'PROJECT_HISTORY'
                      ? this.getPalette().accentPrimary
                      : this.getPalette().dangerAction
                  )
                  .fontColor('#FFFFFF')
                  .borderRadius(8)
                  .onClick(() => {
                    this.getStore().confirmPendingDelete();
                  })
              }
              .width('100%')
            }
            .width('90%')
            .constraintSize({ maxWidth: 420 })
            .padding(18)
            .backgroundColor(this.getPalette().bgOverlayMenu)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 12 })
            .shadow({ radius: 20, color: '#55000000', offsetY: 6 })
            .transition(createDialogCardTransition())
          }
          .width('100%')
          .height('100%')
          .transition(createModalOverlayShellTransition())
        }
        // 4. Phone Large .git Lightweight Import Prompt Dialog (Concurrent Non-.git Body Copy)
        if (this.gitLargeImportPrompt.visible) {
          Stack({ alignContent: Alignment.Center }) {
            Column()
              .width('100%')
              .height('100%')
              .backgroundColor('#88000000')
              .transition(createModalScrimTransition())

            Column({ space: 12 }) {
              Row({ space: 8 }) {
                SymbolGlyph($r('sys.symbol.warning'))
                  .fontSize(20)
                  .fontColor([this.getPalette().bannerWarnText])
                Text('检测到大型 Git 仓库历史')
                  .fontSize(16)
                  .fontWeight(FontWeight.Bold)
                  .fontColor(this.getPalette().textPrimary)
                  .layoutWeight(1)
              }
              .width('100%')
              .alignItems(VerticalAlign.Center)

              Text(
                `项目「${this.gitLargeImportPrompt.projectName}」的 .git 目录体积约 ${formatByteSize(this.gitLargeImportPrompt.dotGitBytes)}（${this.gitLargeImportPrompt.dotGitFiles} 个文件）。`
              )
                .fontSize(13)
                .fontColor(this.getPalette().textSecondary)
                .width('100%')
                .lineHeight(19)

              // Live background body-copy status card
              Column({ space: 8 }) {
                if (this.gitLargeImportPrompt.bodyCopyDone) {
                  Text(
                    `✓ 项目源码本体已复制完成（${this.gitLargeImportPrompt.bodyFilesDone} 个文件，${formatByteSize(this.gitLargeImportPrompt.bodyBytesDone)}），选择「轻量化浏览」可立即打开！`
                  )
                    .fontSize(12)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.getPalette().bannerInfoText)
                    .width('100%')
                    .lineHeight(18)
                } else {
                  Text('正在后台为您并行复制项目源码本体（跳过 .git）...')
                    .fontSize(12)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.getPalette().bannerInfoText)
                    .width('100%')

                  Progress({
                    value: this.computeLargeGitBodyProgressPercent(),
                    total: 100,
                    type: ProgressType.Linear
                  })
                    .width('100%')
                    .height(6)
                    .color(this.getPalette().accentPrimary)

                  Text(
                    `${this.gitLargeImportPrompt.bodyFilesDone} / ${this.gitLargeImportPrompt.bodyFilesTotal} 文件 · ${formatByteSize(this.gitLargeImportPrompt.bodyBytesDone)}`
                  )
                    .fontSize(11)
                    .fontColor(this.getPalette().textSecondary)
                    .width('100%')

                  if (this.gitLargeImportPrompt.bodyCurrentFile.length > 0) {
                    Text(`当前: ${this.gitLargeImportPrompt.bodyCurrentFile}`)
                      .fontSize(10)
                      .fontFamily('monospace')
                      .fontColor(this.getPalette().textMuted)
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                      .width('100%')
                  }
                }
              }
              .width('100%')
              .padding(12)
              .backgroundColor(this.getPalette().bannerInfoBg)
              .border({ width: 1, color: this.getPalette().bannerInfoBorder, radius: 8 })

              Button('轻量化浏览（推荐 · 跳过 .git）')
                .type(ButtonType.Normal)
                .width('100%')
                .height(40)
                .fontSize(13)
                .fontWeight(FontWeight.Medium)
                .backgroundColor(this.getPalette().accentPrimary)
                .fontColor('#FFFFFF')
                .borderRadius(8)
                .onClick(() => {
                  this.getStore().chooseLightweightGitImport();
                })

              Button('保留完整 Git 记录（额外复制 .git）')
                .type(ButtonType.Normal)
                .width('100%')
                .height(40)
                .fontSize(13)
                .backgroundColor(this.getPalette().bgCard)
                .fontColor(this.getPalette().textPrimary)
                .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
                .borderRadius(8)
                .onClick(() => {
                  this.getStore().chooseFullGitImport();
                })

              Button('取消导入')
                .type(ButtonType.Normal)
                .width('100%')
                .height(36)
                .fontSize(13)
                .backgroundColor(this.getPalette().bgRailAndTabbar)
                .fontColor(this.getPalette().textSecondary)
                .borderRadius(8)
                .onClick(() => {
                  this.getStore().cancelGitLargeImport();
                })
            }
            .width('90%')
            .constraintSize({ maxWidth: 440 })
            .padding(18)
            .backgroundColor(this.getPalette().bgOverlayMenu)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 12 })
            .shadow({ radius: 20, color: '#55000000', offsetY: 6 })
            .transition(createDialogCardTransition())
          }
          .width('100%')
          .height('100%')
          .transition(createModalOverlayShellTransition())
        }
      }
      .width('100%')
      .height('100%')
      .transition(createModalOverlayShellTransition())
    }
  }

  private buildDeleteConfirmDetail(): string {
    const req: PendingDeleteConfirmState = this.pendingDeleteConfirm;
    if (req.confirmKind === 'PROJECT_HISTORY') {
      if (req.sourceKind === 'IN_PLACE_AUTHORIZED') {
        return `「${req.displayName}」为本地授权目录项目。移除后仅从历史列表删除并清理本地索引缓存，绝对不会修改或删除您的原始文件夹。`;
      }
      const sizeStr: string = req.bytes > 0 ? `（预计释放 ${formatByteSize(req.bytes)}）` : '';
      return `「${req.displayName}」为私有沙箱副本。确认后将永久删除应用私有沙箱内的该项目副本${sizeStr}及对应索引缓存。`;
    }
    if (req.confirmKind === 'SANDBOX_COPY') {
      return `将永久删除私有沙箱项目副本「${req.displayName}」（释放 ${formatByteSize(req.bytes)}）及其索引缓存与历史记录。`;
    }
    if (req.confirmKind === 'CLEAR_INDEX') {
      return `将删除项目「${req.displayName}」的本地符号索引缓存数据库（${formatByteSize(req.bytes)}），源码本身不受任何影响。`;
    }
    return '将扫描并清除所有已不存在或已脱离历史项目列表的孤儿索引数据库与残余临时文件。';
  }
}

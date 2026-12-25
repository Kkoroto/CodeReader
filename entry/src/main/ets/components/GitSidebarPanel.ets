import {
  GitBranchItemModel,
  GitChangedFileItemModel,
  GitCommitDetailModel,
  GitCommitSummaryModel,
  GitPanelState,
  GitRefCompareSummaryModel,
  GitSidebarSubTab,
  GitTagItemModel,
  GitWorkingStatusEntryModel,
  ProjectDescriptor
} from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_PROJECT,
  UI_KEY_ACTIVE_TAB_PATH,
  UI_KEY_GIT_PANEL,
  UI_KEY_SAFE_BOTTOM_VP,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  LOCAL_STATE_ANIM,
  createAccordionContentTransition,
  createTopBannerTransition,
  createTreeRowExpandTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

interface QuickCompareRefItem {
  key: string;
  label: string;
  refValue: string;
  badge: string;
}

interface RefPickerListRow {
  key: string;
  isSectionHeader: boolean;
  sectionTitle: string;
  refName: string;
  shortOid: string;
  isHead: boolean;
  isTag: boolean;
}

function extractFileName(relPath: string): string {
  const slashIdx: number = relPath.lastIndexOf('/');
  if (slashIdx < 0) {
    return relPath;
  }
  return relPath.substring(slashIdx + 1);
}

function extractDirPath(relPath: string): string {
  const slashIdx: number = relPath.lastIndexOf('/');
  if (slashIdx <= 0) {
    return '';
  }
  return relPath.substring(0, slashIdx);
}

function normalizeStatusBadge(status: string): string {
  const trimmed: string = status.trim().toUpperCase();
  if (trimmed.length === 0) {
    return 'M';
  }
  return trimmed.substring(0, 1);
}

function getGitStatusColor(status: string, palette: ThemePalette): string {
  const code: string = normalizeStatusBadge(status);
  if (code === 'A') {
    return palette.gitStatusAdded;
  }
  if (code === 'D') {
    return palette.gitStatusDeleted;
  }
  if (code === 'R' || code === 'C' || code === 'T') {
    return palette.gitStatusRenamed;
  }
  if (code === 'U' || code === '?') {
    return palette.gitStatusUntracked;
  }
  if (code === 'M') {
    return palette.gitStatusModified;
  }
  return palette.textSecondary;
}

function padTwoDigits(val: number): string {
  return val < 10 ? `0${val}` : `${val}`;
}

function formatCommitDateCompact(epochSec: number): string {
  if (epochSec <= 0) {
    return '';
  }
  const date: Date = new Date(epochSec * 1000);
  const nowYear: number = new Date().getFullYear();
  const year: number = date.getFullYear();
  const month: string = padTwoDigits(date.getMonth() + 1);
  const day: string = padTwoDigits(date.getDate());
  if (year === nowYear) {
    const hour: string = padTwoDigits(date.getHours());
    const minute: string = padTwoDigits(date.getMinutes());
    return `${month}-${day} ${hour}:${minute}`;
  }
  return `${year}-${month}-${day}`;
}

function formatCommitDateFull(epochSec: number): string {
  if (epochSec <= 0) {
    return '';
  }
  const date: Date = new Date(epochSec * 1000);
  const year: number = date.getFullYear();
  const month: string = padTwoDigits(date.getMonth() + 1);
  const day: string = padTwoDigits(date.getDate());
  const hour: string = padTwoDigits(date.getHours());
  const minute: string = padTwoDigits(date.getMinutes());
  return `${year}-${month}-${day} ${hour}:${minute}`;
}

function extractCommitBodyRemainder(commit: GitCommitSummaryModel): string {
  const rawMessage: string = commit.message.trim();
  const summary: string = commit.summary.trim();
  if (rawMessage.length === 0 || rawMessage === summary) {
    return '';
  }
  const newlineIdx: number = rawMessage.indexOf('\n');
  if (newlineIdx >= 0) {
    return rawMessage.substring(newlineIdx + 1).trim();
  }
  if (summary.length > 0 && rawMessage.startsWith(summary)) {
    return rawMessage.substring(summary.length).trim();
  }
  return rawMessage;
}

function formatParentOids(parentOids: Array<string>): string {
  const shorts: Array<string> = [];
  for (let i = 0; i < parentOids.length; i++) {
    const oid: string = parentOids[i];
    shorts.push(oid.length > 7 ? oid.substring(0, 7) : oid);
  }
  return shorts.join(', ');
}

@Component
export struct GitSidebarPanel {
  @Prop isTouchCompact: boolean = false;
  @Prop showCloseDrawerBtn: boolean = false;

  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_SAFE_BOTTOM_VP) safeBottomVp: number = 0;
  @StorageLink(UI_KEY_ACTIVE_PROJECT) activeProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_ACTIVE_TAB_PATH) activeTabRelPath: string = '';
  @StorageLink(UI_KEY_GIT_PANEL) @Watch('onGitPanelChanged') gitPanel: GitPanelState = {
    loadingRepo: false,
    runtimeAvailable: true,
    repo: {
      ok: false,
      available: true,
      isGitRepo: false,
      headRef: '',
      headBranch: '',
      headOid: '',
      headShortOid: '',
      isDetached: false,
      isUnborn: false,
      isBare: false,
      branches: [],
      tags: [],
      errorMessage: ''
    },
    activeSubTab: 'STATUS',
    selectedRef: '',
    filterCurrentFileOnly: false,
    filterRelPath: '',
    commits: [],
    commitsHasMore: false,
    commitsLoading: false,
    selectedCommitOid: '',
    commitDetailLoading: false,
    commitDetail: null,
    statusLoading: false,
    workingStatus: {
      ok: true,
      headOid: '',
      truncated: false,
      entries: [],
      errorMessage: ''
    },
    compareBaseRef: '',
    compareTargetRef: '',
    compareLoading: false,
    compareSummary: null,
    errorBanner: ''
  };

  @State refPickerOpen: boolean = false;
  @State baseInputText: string = '';
  @State targetInputText: string = '';
  @State pickForTarget: boolean = true;

  private compareChipScroller: Scroller = new Scroller();

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  aboutToAppear(): void {
    this.baseInputText = this.gitPanel.compareBaseRef;
    this.targetInputText = this.gitPanel.compareTargetRef;
  }

  onGitPanelChanged(): void {
    if (this.gitPanel.compareBaseRef !== this.baseInputText) {
      this.baseInputText = this.gitPanel.compareBaseRef;
    }
    if (this.gitPanel.compareTargetRef !== this.targetInputText) {
      this.targetInputText = this.gitPanel.compareTargetRef;
    }
    if (!this.gitPanel.repo.isGitRepo && this.refPickerOpen) {
      this.refPickerOpen = false;
    }
  }

  private getHeadDisplayLabel(): string {
    if (this.gitPanel.repo.isUnborn) {
      return '空仓库 (Unborn)';
    }
    if (this.gitPanel.repo.isDetached) {
      const shortOid: string = this.gitPanel.repo.headShortOid;
      return shortOid.length > 0 ? `HEAD @ ${shortOid}` : 'HEAD (游离)';
    }
    if (this.gitPanel.repo.headBranch.length > 0) {
      return this.gitPanel.repo.headBranch;
    }
    return 'HEAD';
  }

  private isViewingNonHeadRef(): boolean {
    const sel: string = this.gitPanel.selectedRef.trim();
    if (sel.length === 0 || sel === 'HEAD') {
      return false;
    }
    if (this.gitPanel.repo.headBranch.length > 0 && sel === this.gitPanel.repo.headBranch) {
      return false;
    }
    if (this.gitPanel.repo.headRef.length > 0 && sel === this.gitPanel.repo.headRef) {
      return false;
    }
    return true;
  }

  private isRefCurrentlySelected(refName: string, isHeadBranch: boolean): boolean {
    const sel: string = this.gitPanel.selectedRef.trim();
    if (sel.length === 0 || sel === 'HEAD') {
      return isHeadBranch;
    }
    return sel === refName;
  }

  private buildRefPickerRows(): Array<RefPickerListRow> {
    const rows: Array<RefPickerListRow> = [];
    const branches: Array<GitBranchItemModel> = this.gitPanel.repo.branches;
    const tags: Array<GitTagItemModel> = this.gitPanel.repo.tags;

    if (branches.length > 0) {
      rows.push({
        key: 'sec:branches',
        isSectionHeader: true,
        sectionTitle: `本地分支 (${branches.length})`,
        refName: '',
        shortOid: '',
        isHead: false,
        isTag: false
      });
      for (let i = 0; i < branches.length; i++) {
        const br: GitBranchItemModel = branches[i];
        rows.push({
          key: `br:${br.name}:${br.oid}`,
          isSectionHeader: false,
          sectionTitle: '',
          refName: br.name,
          shortOid: br.shortOid,
          isHead: br.isHead,
          isTag: false
        });
      }
    }

    if (tags.length > 0) {
      rows.push({
        key: 'sec:tags',
        isSectionHeader: true,
        sectionTitle: `标签 (${tags.length})`,
        refName: '',
        shortOid: '',
        isHead: false,
        isTag: true
      });
      for (let i = 0; i < tags.length; i++) {
        const tag: GitTagItemModel = tags[i];
        rows.push({
          key: `tag:${tag.name}:${tag.oid}`,
          isSectionHeader: false,
          sectionTitle: '',
          refName: tag.name,
          shortOid: tag.shortOid,
          isHead: false,
          isTag: true
        });
      }
    }

    return rows;
  }

  private buildQuickCompareRefs(): Array<QuickCompareRefItem> {
    const items: Array<QuickCompareRefItem> = [];
    const seen: Set<string> = new Set<string>();

    const pushRef = (label: string, refValue: string, badge: string): void => {
      if (refValue.length === 0 || seen.has(refValue)) {
        return;
      }
      seen.add(refValue);
      items.push({
        key: `qref:${badge}:${refValue}`,
        label: label,
        refValue: refValue,
        badge: badge
      });
    };

    if (!this.gitPanel.repo.isUnborn) {
      pushRef('HEAD', 'HEAD', 'REF');
      pushRef('HEAD~1', 'HEAD~1', 'REF');
    }

    const branches: Array<GitBranchItemModel> = this.gitPanel.repo.branches;
    const maxBranches: number = Math.min(branches.length, 8);
    for (let i = 0; i < maxBranches; i++) {
      pushRef(branches[i].name, branches[i].name, 'BR');
    }

    const tags: Array<GitTagItemModel> = this.gitPanel.repo.tags;
    const maxTags: number = Math.min(tags.length, 6);
    for (let i = 0; i < maxTags; i++) {
      pushRef(tags[i].name, tags[i].name, 'TAG');
    }

    const commits: Array<GitCommitSummaryModel> = this.gitPanel.commits;
    const maxCommits: number = Math.min(commits.length, 4);
    for (let i = 0; i < maxCommits; i++) {
      const shortOid: string = commits[i].shortOid;
      if (shortOid.length > 0) {
        pushRef(shortOid, shortOid, 'OID');
      }
    }

    return items;
  }

  private hasQuickCompareRefs(): boolean {
    return (
      !this.gitPanel.repo.isUnborn ||
      this.gitPanel.repo.branches.length > 0 ||
      this.gitPanel.repo.tags.length > 0 ||
      this.gitPanel.commits.length > 0
    );
  }

  private applyQuickCompareChip(refValue: string): void {
    if (this.pickForTarget) {
      this.targetInputText = refValue;
      this.getStore().setGitCompareRefs(this.baseInputText, refValue);
    } else {
      this.baseInputText = refValue;
      this.getStore().setGitCompareRefs(refValue, this.targetInputText);
    }
  }

  private triggerSwapCompareRefs(): void {
    if (
      this.gitPanel.compareBaseRef !== this.baseInputText ||
      this.gitPanel.compareTargetRef !== this.targetInputText
    ) {
      this.getStore().setGitCompareRefs(this.baseInputText, this.targetInputText);
    }
    this.getStore().swapGitCompareRefs();
  }

  private triggerRunCompare(): void {
    const baseTrimmed: string = this.baseInputText.trim();
    const targetTrimmed: string = this.targetInputText.trim();
    if (baseTrimmed.length === 0 || targetTrimmed.length === 0) {
      return;
    }
    this.getStore().setGitCompareRefs(baseTrimmed, targetTrimmed);
    this.getStore().runGitRefCompare();
  }

  @Builder
  private buildPanelHeader() {
    Row({ space: 6 }) {
      SymbolGlyph($r('sys.symbol.arrow_triangle_merge'))
        .fontSize(14)
        .fontColor([this.getPalette().accentText])

      Text('Git 仓库')
        .fontSize(12)
        .fontWeight(FontWeight.Bold)
        .fontColor(this.getPalette().textPrimary)
        .maxLines(1)
        .layoutWeight(1)

      Button() {
        SymbolGlyph($r('sys.symbol.arrow_clockwise'))
          .fontSize(14)
          .fontColor([
            this.gitPanel.loadingRepo
              ? this.getPalette().textMuted
              : this.getPalette().textSecondary
          ])
      }
      .type(ButtonType.Normal)
      .width(28)
      .height(28)
      .padding(0)
      .backgroundColor(Color.Transparent)
      .borderRadius(4)
      .enabled(!this.gitPanel.loadingRepo && this.activeProject !== null)
      .onClick(() => {
        this.getStore().refreshGitStateForActiveProject();
      })

      if (this.showCloseDrawerBtn) {
        Button() {
          SymbolGlyph($r('sys.symbol.xmark'))
            .fontSize(14)
            .fontColor([this.getPalette().textSecondary])
        }
        .type(ButtonType.Normal)
        .width(28)
        .height(28)
        .padding(0)
        .backgroundColor(Color.Transparent)
        .borderRadius(4)
        .onClick(() => {
          this.getStore().setDrawerOpen(false);
        })
      }
    }
    .width('100%')
    .height(38)
    .padding({ left: 10, right: 6 })
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildNonRepoOrUnavailableState() {
    Column({ space: 12 }) {
      if (this.gitPanel.loadingRepo && !this.gitPanel.repo.isGitRepo) {
        Column({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.clock'))
            .fontSize(26)
            .fontColor([this.getPalette().accentText])
          Text('正在检测 Git 仓库...')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
          Text('纯离线只读解析本地 .git 元数据')
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
        }
        .width('100%')
        .padding(20)
        .alignItems(HorizontalAlign.Center)
      } else if (!this.gitPanel.runtimeAvailable) {
        Column({ space: 10 }) {
          SymbolGlyph($r('sys.symbol.info_circle'))
            .fontSize(26)
            .fontColor([this.getPalette().bannerWarnText])
          Text('Git 离线引擎未就绪')
            .fontSize(13)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
            .textAlign(TextAlign.Center)
          Text('当前运行环境未加载离线 Git 原生模块，仍可正常使用代码树、大纲和符号检索浏览源码。')
            .fontSize(11)
            .fontColor(this.getPalette().textSecondary)
            .textAlign(TextAlign.Center)
            .lineHeight(17)
          Button('重新检测')
            .type(ButtonType.Normal)
            .height(30)
            .fontSize(11)
            .padding({ left: 14, right: 14 })
            .backgroundColor(this.getPalette().bgCard)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
            .enabled(this.activeProject !== null)
            .onClick(() => {
              this.getStore().refreshGitStateForActiveProject();
            })
        }
        .width('100%')
        .padding(16)
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })
        .alignItems(HorizontalAlign.Center)
      } else {
        Column({ space: 10 }) {
          SymbolGlyph($r('sys.symbol.arrow_triangle_merge'))
            .fontSize(26)
            .fontColor([this.getPalette().textMuted])
          Text('当前项目未检测到 .git 仓库数据')
            .fontSize(13)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
            .textAlign(TextAlign.Center)
          Text('若该项目未初始化 Git，或在手机端导入时选择了「轻量化浏览（跳过 .git）」，将仅提供只读源码浏览。')
            .fontSize(11)
            .fontColor(this.getPalette().textSecondary)
            .textAlign(TextAlign.Center)
            .lineHeight(17)
          if (this.gitPanel.errorBanner.length > 0) {
            Text(this.gitPanel.errorBanner)
              .fontSize(10)
              .fontColor(this.getPalette().textMuted)
              .textAlign(TextAlign.Center)
              .maxLines(3)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
          }
          Button('重新检测')
            .type(ButtonType.Normal)
            .height(30)
            .fontSize(11)
            .padding({ left: 14, right: 14 })
            .backgroundColor(this.getPalette().accentPrimarySubtle)
            .fontColor(this.getPalette().accentText)
            .border({ width: 1, color: this.getPalette().accentPrimary, radius: 6 })
            .enabled(this.activeProject !== null && !this.gitPanel.loadingRepo)
            .onClick(() => {
              this.getStore().refreshGitStateForActiveProject();
            })
        }
        .width('100%')
        .padding(16)
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })
        .alignItems(HorizontalAlign.Center)
      }
    }
    .width('100%')
    .layoutWeight(1)
    .padding(14)
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
  }

  @Builder
  private buildRepoOverviewBar() {
    Column({ space: 6 }) {
      Row({ space: 6 }) {
        SymbolGlyph($r('sys.symbol.arrow_triangle_merge'))
          .fontSize(13)
          .fontColor([this.getPalette().accentText])

        Text(this.getHeadDisplayLabel())
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)

        Text('只读')
          .fontSize(10)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().badgeInPlaceText)
          .padding({ left: 6, right: 6, top: 2, bottom: 2 })
          .backgroundColor(this.getPalette().badgeInPlaceBg)
          .borderRadius(4)
      }
      .width('100%')

      Row({ space: 6 }) {
        Button() {
          Row({ space: 4 }) {
            Text(
              `切换查看引用 (分支 ${this.gitPanel.repo.branches.length} · 标签 ${this.gitPanel.repo.tags.length})`
            )
              .fontSize(10)
              .fontColor(
                this.refPickerOpen
                  ? this.getPalette().accentText
                  : this.getPalette().textSecondary
              )
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            SymbolGlyph($r('sys.symbol.chevron_right'))
              .fontSize(11)
              .fontColor([
                this.refPickerOpen
                  ? this.getPalette().accentText
                  : this.getPalette().textMuted
              ])
              .rotate({ angle: this.refPickerOpen ? 90 : 0 })
              .animation(LOCAL_STATE_ANIM)
          }
          .width('100%')
          .padding({ left: 8, right: 8 })
        }
        .type(ButtonType.Normal)
        .layoutWeight(1)
        .height(this.isTouchCompact ? 30 : 26)
        .backgroundColor(
          this.refPickerOpen
            ? this.getPalette().accentPrimarySubtle
            : this.getPalette().bgCard
        )
        .border({
          width: 1,
          color: this.refPickerOpen
            ? this.getPalette().accentPrimary
            : this.getPalette().borderSubtle,
          radius: 5
        })
        .animation(LOCAL_COLOR_ANIM)
        .onClick(() => {
          this.refPickerOpen = !this.refPickerOpen;
        })
      }
      .width('100%')

      if (this.refPickerOpen) {
        Column({ space: 4 }) {
          Text('纯只读切换查看引用，不会改动本地工作区或 HEAD')
            .fontSize(10)
            .fontColor(this.getPalette().textMuted)
            .width('100%')
            .padding({ left: 8, right: 8, top: 6, bottom: 2 })

          if (
            this.gitPanel.repo.branches.length === 0 &&
            this.gitPanel.repo.tags.length === 0
          ) {
            Text('当前仓库暂无可切换的本地分支或标签')
              .fontSize(11)
              .fontColor(this.getPalette().textMuted)
              .padding(10)
              .width('100%')
              .textAlign(TextAlign.Center)
          } else {
            List() {
              ForEach(
                this.buildRefPickerRows(),
                (row: RefPickerListRow) => {
                  ListItem() {
                    if (row.isSectionHeader) {
                      Row() {
                        Text(row.sectionTitle)
                          .fontSize(10)
                          .fontWeight(FontWeight.Bold)
                          .fontColor(this.getPalette().textMuted)
                      }
                      .width('100%')
                      .padding({ left: 8, right: 8, top: 6, bottom: 3 })
                      .backgroundColor(this.getPalette().bgRailAndTabbar)
                    } else {
                      Row({ space: 6 }) {
                        if (row.isTag) {
                          Text('TAG')
                            .fontSize(9)
                            .fontWeight(FontWeight.Bold)
                            .fontColor(this.getPalette().badgeSandboxText)
                            .padding({ left: 4, right: 4, top: 1, bottom: 1 })
                            .backgroundColor(this.getPalette().badgeSandboxBg)
                            .borderRadius(3)
                        } else {
                          SymbolGlyph($r('sys.symbol.arrow_triangle_merge'))
                            .fontSize(11)
                            .fontColor([
                              row.isHead
                                ? this.getPalette().accentText
                                : this.getPalette().textMuted
                            ])
                        }

                        Text(row.refName)
                          .fontSize(11)
                          .fontWeight(
                            this.isRefCurrentlySelected(row.refName, row.isHead)
                              ? FontWeight.Bold
                              : FontWeight.Normal
                          )
                          .fontColor(
                            this.isRefCurrentlySelected(row.refName, row.isHead)
                              ? this.getPalette().accentText
                              : this.getPalette().textPrimary
                          )
                          .maxLines(1)
                          .textOverflow({ overflow: TextOverflow.Ellipsis })
                          .layoutWeight(1)

                        if (row.isHead) {
                          Text('HEAD')
                            .fontSize(9)
                            .fontWeight(FontWeight.Medium)
                            .fontColor(this.getPalette().badgeInPlaceText)
                            .padding({ left: 4, right: 4, top: 1, bottom: 1 })
                            .backgroundColor(this.getPalette().badgeInPlaceBg)
                            .borderRadius(3)
                        }

                        if (row.shortOid.length > 0) {
                          Text(row.shortOid)
                            .fontSize(10)
                            .fontFamily('monospace')
                            .fontColor(this.getPalette().textMuted)
                        }

                        if (this.isRefCurrentlySelected(row.refName, row.isHead)) {
                          SymbolGlyph($r('sys.symbol.checkmark'))
                            .fontSize(11)
                            .fontColor([this.getPalette().accentText])
                        }
                      }
                      .width('100%')
                      .height(this.isTouchCompact ? 34 : 28)
                      .padding({ left: 8, right: 8 })
                      .backgroundColor(
                        this.isRefCurrentlySelected(row.refName, row.isHead)
                          ? this.getPalette().highlightActiveLine
                          : Color.Transparent
                      )
                      .onClick(() => {
                        this.refPickerOpen = false;
                        this.getStore().selectGitViewingRef(row.refName);
                      })
                    }
                  }
                },
                (row: RefPickerListRow) =>
                  `${row.key}:${this.gitPanel.selectedRef}`
              )
            }
            .width('100%')
            .constraintSize({ maxHeight: 184 })
            .scrollBar(BarState.Auto)
            .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
          }
        }
        .width('100%')
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
        .transition(createAccordionContentTransition())
      }

      if (this.activeTabRelPath.length > 0 && !this.gitPanel.repo.isUnborn) {
        Row({ space: 6 }) {
          Button() {
            Row({ space: 4 }) {
              SymbolGlyph($r('sys.symbol.doc_plaintext'))
                .fontSize(11)
                .fontColor([this.getPalette().accentText])
              Text('当前文件 Blame')
                .fontSize(10)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.getPalette().accentText)
              Text(`· ${extractFileName(this.activeTabRelPath)}`)
                .fontSize(10)
                .fontColor(this.getPalette().textSecondary)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .layoutWeight(1)
            }
            .width('100%')
            .padding({ left: 8, right: 8 })
          }
          .type(ButtonType.Normal)
          .width('100%')
          .height(this.isTouchCompact ? 30 : 26)
          .backgroundColor(this.getPalette().accentPrimarySubtle)
          .border({ width: 1, color: this.getPalette().accentPrimary, radius: 5 })
          .onClick(() => {
            this.getStore().openBlameForActiveTab();
          })
        }
        .width('100%')
      }
    }
    .width('100%')
    .padding({ left: 8, right: 8, top: 8, bottom: 8 })
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildSubTabButton(tab: GitSidebarSubTab, label: string) {
    Button(label)
      .type(ButtonType.Normal)
      .layoutWeight(1)
      .height(this.isTouchCompact ? 32 : 28)
      .fontSize(11)
      .fontWeight(
        this.gitPanel.activeSubTab === tab ? FontWeight.Bold : FontWeight.Normal
      )
      .padding({ left: 4, right: 4 })
      .backgroundColor(
        this.gitPanel.activeSubTab === tab
          ? this.getPalette().accentPrimary
          : this.getPalette().bgCard
      )
      .fontColor(
        this.gitPanel.activeSubTab === tab
          ? '#FFFFFF'
          : this.getPalette().textSecondary
      )
      .border({
        width: 1,
        color: this.gitPanel.activeSubTab === tab
          ? this.getPalette().accentPrimary
          : this.getPalette().borderSubtle,
        radius: 6
      })
      .animation(LOCAL_COLOR_ANIM)
      .onClick(() => {
        this.getStore().setGitSidebarSubTab(tab);
      })
  }

  @Builder
  private buildSubTabBar() {
    Row({ space: 6 }) {
      this.buildSubTabButton(
        'STATUS',
        `变更 (${this.gitPanel.workingStatus.entries.length})`
      );
      this.buildSubTabButton('HISTORY', '提交');
      this.buildSubTabButton('COMPARE', '对比');
    }
    .width('100%')
    .padding({ left: 8, right: 8, top: 7, bottom: 7 })
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildStatusBadge(status: string) {
    Text(normalizeStatusBadge(status))
      .fontSize(10)
      .fontWeight(FontWeight.Bold)
      .fontFamily('monospace')
      .fontColor(getGitStatusColor(status, this.getPalette()))
      .width(20)
      .height(20)
      .textAlign(TextAlign.Center)
      .backgroundColor(this.getPalette().bgCard)
      .border({
        width: 1,
        color: getGitStatusColor(status, this.getPalette()),
        radius: 4
      })
  }

  @Builder
  private buildWorkingStatusRow(entry: GitWorkingStatusEntryModel) {
    Row({ space: 6 }) {
      Row({ space: 8 }) {
        this.buildStatusBadge(entry.status);

        Column({ space: 2 }) {
          Row({ space: 5 }) {
            Text(extractFileName(entry.path))
              .fontSize(this.isTouchCompact ? 12 : 11)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().textPrimary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            if (entry.staged) {
              Text('暂存')
                .fontSize(9)
                .fontColor(this.getPalette().gitStatusAdded)
                .padding({ left: 4, right: 4, top: 1, bottom: 1 })
                .backgroundColor(this.getPalette().diffAddBg)
                .borderRadius(3)
            }

            if (entry.unstaged) {
              Text('未暂存')
                .fontSize(9)
                .fontColor(this.getPalette().badgeSandboxText)
                .padding({ left: 4, right: 4, top: 1, bottom: 1 })
                .backgroundColor(this.getPalette().badgeSandboxBg)
                .borderRadius(3)
            }
          }
          .width('100%')

          if (extractDirPath(entry.path).length > 0) {
            Text(extractDirPath(entry.path))
              .fontSize(10)
              .fontColor(this.getPalette().textMuted)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .width('100%')
          }
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)
      }
      .layoutWeight(1)
      .padding({ top: 7, bottom: 7 })
      .onClick(() => {
        this.getStore().openWorkingFileDiff(entry.path);
      })

      Button('源码')
        .type(ButtonType.Normal)
        .height(this.isTouchCompact ? 28 : 24)
        .fontSize(10)
        .padding({ left: 7, right: 7 })
        .backgroundColor(this.getPalette().bgCard)
        .fontColor(this.getPalette().textSecondary)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
        .onClick(() => {
          this.getStore().openFileFromGitPath(entry.path);
        })
    }
    .width('100%')
    .padding({ left: 8, right: 8 })
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildStatusTabContent() {
    Column() {
      if (
        this.gitPanel.statusLoading &&
        this.gitPanel.workingStatus.entries.length === 0
      ) {
        Column({ space: 6 }) {
          SymbolGlyph($r('sys.symbol.clock'))
            .fontSize(20)
            .fontColor([this.getPalette().accentText])
          Text('正在扫描工作区变更...')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (this.gitPanel.repo.isBare) {
        Column({ space: 6 }) {
          Text('裸仓库不含工作区文件')
            .fontSize(12)
            .fontColor(this.getPalette().textMuted)
        }
        .width('100%')
        .layoutWeight(1)
        .padding(16)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (this.gitPanel.workingStatus.entries.length === 0) {
        Column({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.checkmark'))
            .fontSize(24)
            .fontColor([this.getPalette().gitStatusAdded])
          Text('✓ 工作区与 HEAD 一致（无未提交修改）')
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
            .textAlign(TextAlign.Center)
          Text('点击任意变更文件可查看与 HEAD 的统一差异，或切换至「提交」查看历史。')
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
            .lineHeight(16)
        }
        .width('100%')
        .padding(16)
        .margin(12)
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
        .alignItems(HorizontalAlign.Center)
      } else {
        if (this.gitPanel.workingStatus.truncated) {
          Row({ space: 6 }) {
            SymbolGlyph($r('sys.symbol.warning'))
              .fontSize(12)
              .fontColor([this.getPalette().bannerWarnText])
            Text(
              `变更条目过多，已截断显示前 ${this.gitPanel.workingStatus.entries.length} 项`
            )
              .fontSize(10)
              .fontColor(this.getPalette().bannerWarnText)
              .layoutWeight(1)
          }
          .width('100%')
          .padding({ left: 8, right: 8, top: 5, bottom: 5 })
          .backgroundColor(this.getPalette().bannerWarnBg)
          .border({ width: { bottom: 1 }, color: this.getPalette().bannerWarnBorder })
          .transition(createTopBannerTransition())
        }

        List() {
          ForEach(
            this.gitPanel.workingStatus.entries,
            (entry: GitWorkingStatusEntryModel) => {
              ListItem() {
                this.buildWorkingStatusRow(entry);
              }
              .transition(createTreeRowExpandTransition())
            },
            (entry: GitWorkingStatusEntryModel) =>
              `wt:${entry.path}:${entry.status}:${entry.staged}:${entry.unstaged}`
          )
        }
        .width('100%')
        .layoutWeight(1)
        .scrollBar(BarState.Auto)
        .contentEndOffset(this.safeBottomVp)
        .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
      }
    }
    .width('100%')
    .layoutWeight(1)
  }

  @Builder
  private buildChangedFileRow(
    file: GitChangedFileItemModel,
    onTapFile: () => void,
    snapshotBtnLabel: string,
    onTapSnapshot: () => void
  ) {
    Row({ space: 6 }) {
      Row({ space: 8 }) {
        this.buildStatusBadge(file.status);

        Column({ space: 2 }) {
          Text(extractFileName(file.path))
            .fontSize(this.isTouchCompact ? 12 : 11)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')

          if (file.oldPath.length > 0 && file.oldPath !== file.path) {
            Text(`${file.oldPath} → ${file.path}`)
              .fontSize(10)
              .fontColor(this.getPalette().textMuted)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .width('100%')
          } else if (extractDirPath(file.path).length > 0) {
            Text(extractDirPath(file.path))
              .fontSize(10)
              .fontColor(this.getPalette().textMuted)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .width('100%')
          }
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        if (file.isBinary) {
          Text('[二进制]')
            .fontSize(10)
            .fontColor(this.getPalette().badgeSandboxText)
            .padding({ left: 5, right: 5, top: 2, bottom: 2 })
            .backgroundColor(this.getPalette().badgeSandboxBg)
            .borderRadius(4)
        } else {
          Row({ space: 4 }) {
            if (file.additions > 0) {
              Text(`+${file.additions}`)
                .fontSize(10)
                .fontFamily('monospace')
                .fontWeight(FontWeight.Medium)
                .fontColor(this.getPalette().diffAddText)
            }
            if (file.deletions > 0) {
              Text(`-${file.deletions}`)
                .fontSize(10)
                .fontFamily('monospace')
                .fontWeight(FontWeight.Medium)
                .fontColor(this.getPalette().diffDelText)
            }
            if (file.additions === 0 && file.deletions === 0) {
              Text('0')
                .fontSize(10)
                .fontFamily('monospace')
                .fontColor(this.getPalette().textMuted)
            }
          }
        }
      }
      .layoutWeight(1)
      .padding({ top: 7, bottom: 7 })
      .onClick(() => {
        onTapFile();
      })

      if (snapshotBtnLabel.length > 0) {
        Button(snapshotBtnLabel)
          .type(ButtonType.Normal)
          .height(this.isTouchCompact ? 28 : 24)
          .fontSize(10)
          .padding({ left: 6, right: 6 })
          .backgroundColor(this.getPalette().bgCard)
          .fontColor(this.getPalette().accentText)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
          .onClick(() => {
            onTapSnapshot();
          })
      }
    }
    .width('100%')
    .padding({ left: 8, right: 8 })
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildCommitDetailView() {
    Column() {
      // Detail Top Bar
      Row({ space: 6 }) {
        Button() {
          Row({ space: 4 }) {
            SymbolGlyph($r('sys.symbol.arrow_left'))
              .fontSize(12)
              .fontColor([this.getPalette().accentText])
            Text('返回提交列表')
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().accentText)
          }
          .padding({ left: 6, right: 8 })
        }
        .type(ButtonType.Normal)
        .height(26)
        .backgroundColor(this.getPalette().accentPrimarySubtle)
        .borderRadius(5)
        .onClick(() => {
          this.getStore().clearSelectedGitCommit();
        })

        Blank()

        Text(
          this.gitPanel.selectedCommitOid.length > 7
            ? this.gitPanel.selectedCommitOid.substring(0, 7)
            : this.gitPanel.selectedCommitOid
        )
          .fontSize(10)
          .fontFamily('monospace')
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().accentText)
          .padding({ left: 6, right: 6, top: 2, bottom: 2 })
          .backgroundColor(this.getPalette().bgCard)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
      }
      .width('100%')
      .height(36)
      .padding({ left: 8, right: 8 })
      .backgroundColor(this.getPalette().bgRailAndTabbar)
      .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

      if (
        this.gitPanel.commitDetailLoading &&
        (this.gitPanel.commitDetail === null ||
          this.gitPanel.commitDetail.commit === null)
      ) {
        Column({ space: 6 }) {
          SymbolGlyph($r('sys.symbol.clock'))
            .fontSize(20)
            .fontColor([this.getPalette().accentText])
          Text('正在加载提交详情...')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (
        this.gitPanel.commitDetail !== null &&
        this.gitPanel.commitDetail.ok &&
        this.gitPanel.commitDetail.commit !== null
      ) {
        this.buildCommitDetailLoadedList(
          this.gitPanel.commitDetail,
          this.gitPanel.commitDetail.commit
        );
      } else {
        Column({ space: 6 }) {
          SymbolGlyph($r('sys.symbol.warning'))
            .fontSize(20)
            .fontColor([this.getPalette().bannerWarnText])
          Text(
            this.gitPanel.commitDetail !== null &&
              this.gitPanel.commitDetail.errorMessage.length > 0
              ? this.gitPanel.commitDetail.errorMessage
              : '无法读取该提交的变更详情'
          )
            .fontSize(11)
            .fontColor(this.getPalette().textSecondary)
            .textAlign(TextAlign.Center)
        }
        .width('100%')
        .layoutWeight(1)
        .padding(16)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      }
    }
    .width('100%')
    .layoutWeight(1)
  }

  @Builder
  private buildCommitDetailLoadedList(
    detail: GitCommitDetailModel,
    commit: GitCommitSummaryModel
  ) {
    List() {
      // Commit Metadata Card
      ListItem() {
        Column({ space: 6 }) {
          Text(commit.summary.length > 0 ? commit.summary : '(无提交说明)')
            .fontSize(13)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
            .lineHeight(18)
            .width('100%')

          if (extractCommitBodyRemainder(commit).length > 0) {
            Text(extractCommitBodyRemainder(commit))
              .fontSize(11)
              .fontColor(this.getPalette().textSecondary)
              .lineHeight(16)
              .width('100%')
              .padding({ top: 2 })
          }

          Row({ space: 6 }) {
            Text(
              commit.authorName.length > 0 ? commit.authorName : '未知作者'
            )
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().textPrimary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            Text(formatCommitDateFull(commit.authorTimeSec))
              .fontSize(10)
              .fontFamily('monospace')
              .fontColor(this.getPalette().textMuted)
          }
          .width('100%')
          .padding({ top: 2 })

          if (commit.parentOids.length > 0) {
            Text(`父提交: ${formatParentOids(commit.parentOids)}`)
              .fontSize(10)
              .fontFamily('monospace')
              .fontColor(this.getPalette().textMuted)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .width('100%')
          }

          Row({ space: 8 }) {
            Text(`变更文件 ${detail.files.length} 个`)
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().textSecondary)
              .layoutWeight(1)

            Text(`+${detail.totalAdditions}`)
              .fontSize(11)
              .fontFamily('monospace')
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().diffAddText)

            Text(`-${detail.totalDeletions}`)
              .fontSize(11)
              .fontFamily('monospace')
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().diffDelText)
          }
          .width('100%')
          .padding({ top: 6 })
          .border({ width: { top: 1 }, color: this.getPalette().borderSubtle })
        }
        .width('100%')
        .padding(10)
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
      }

      if (detail.files.length === 0) {
        ListItem() {
          Text('该提交未包含文件改动')
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .width('100%')
            .textAlign(TextAlign.Center)
            .padding(20)
        }
      } else {
        ForEach(
          detail.files,
          (file: GitChangedFileItemModel, idx: number) => {
            ListItem() {
              this.buildChangedFileRow(
                file,
                () => {
                  this.getStore().openCommitFileDiff(commit.oid, file.path);
                },
                normalizeStatusBadge(file.status) !== 'D'
                  ? '快照'
                  : (commit.parentOids.length > 0 ? '旧快照' : ''),
                () => {
                  if (normalizeStatusBadge(file.status) !== 'D') {
                    this.getStore().openGitBlobSnapshot(
                      commit.oid,
                      file.path,
                      commit.summary
                    );
                  } else if (commit.parentOids.length > 0) {
                    this.getStore().openGitBlobSnapshot(
                      commit.parentOids[0],
                      file.oldPath.length > 0 ? file.oldPath : file.path,
                      commit.summary
                    );
                  }
                }
              );
            }
            .transition(createTreeRowExpandTransition())
          },
          (file: GitChangedFileItemModel, idx: number) =>
            `cf:${commit.oid}:${idx}:${file.path}:${file.status}`
        )
      }
    }
    .width('100%')
    .layoutWeight(1)
    .scrollBar(BarState.Auto)
    .contentEndOffset(this.safeBottomVp)
    .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
  }

  @Builder
  private buildCommitListRow(commit: GitCommitSummaryModel) {
    Column({ space: 4 }) {
      Row({ space: 5 }) {
        Text(
          commit.shortOid.length > 0
            ? commit.shortOid
            : commit.oid.substring(0, 7)
        )
          .fontSize(10)
          .fontFamily('monospace')
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().accentText)
          .padding({ left: 5, right: 5, top: 1, bottom: 1 })
          .backgroundColor(this.getPalette().accentPrimarySubtle)
          .borderRadius(4)

        if (commit.parentOids.length > 1) {
          Text('合并')
            .fontSize(9)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().badgeSandboxText)
            .padding({ left: 4, right: 4, top: 1, bottom: 1 })
            .backgroundColor(this.getPalette().badgeSandboxBg)
            .borderRadius(3)
        }

        Blank()

        Text(formatCommitDateCompact(commit.authorTimeSec))
          .fontSize(10)
          .fontFamily('monospace')
          .fontColor(this.getPalette().textMuted)
      }
      .width('100%')

      Text(commit.summary.length > 0 ? commit.summary : '(无提交说明)')
        .fontSize(this.isTouchCompact ? 12 : 11)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.getPalette().textPrimary)
        .maxLines(2)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .lineHeight(16)
        .width('100%')

      Text(commit.authorName.length > 0 ? commit.authorName : '未知作者')
        .fontSize(10)
        .fontColor(this.getPalette().textSecondary)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .width('100%')
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 8, bottom: 8 })
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
    .onClick(() => {
      this.getStore().selectGitCommit(commit.oid);
    })
  }

  @Builder
  private buildHistoryTabContent() {
    if (this.gitPanel.selectedCommitOid.length > 0) {
      this.buildCommitDetailView();
    } else {
      Column() {
        // Filter Bar
        Column({ space: 5 }) {
          Row({ space: 6 }) {
            Button('全部提交')
              .type(ButtonType.Normal)
              .height(26)
              .fontSize(11)
              .padding({ left: 10, right: 10 })
              .backgroundColor(
                !this.gitPanel.filterCurrentFileOnly
                  ? this.getPalette().accentPrimarySubtle
                  : this.getPalette().bgCard
              )
              .fontColor(
                !this.gitPanel.filterCurrentFileOnly
                  ? this.getPalette().accentText
                  : this.getPalette().textSecondary
              )
              .border({
                width: 1,
                color: !this.gitPanel.filterCurrentFileOnly
                  ? this.getPalette().accentPrimary
                  : this.getPalette().borderSubtle,
                radius: 5
              })
              .animation(LOCAL_COLOR_ANIM)
              .onClick(() => {
                if (this.gitPanel.filterCurrentFileOnly) {
                  this.getStore().toggleGitHistoryCurrentFileFilter();
                }
              })

            Button('当前文件')
              .type(ButtonType.Normal)
              .height(26)
              .fontSize(11)
              .padding({ left: 10, right: 10 })
              .backgroundColor(
                this.gitPanel.filterCurrentFileOnly
                  ? this.getPalette().accentPrimarySubtle
                  : this.getPalette().bgCard
              )
              .fontColor(
                this.gitPanel.filterCurrentFileOnly
                  ? this.getPalette().accentText
                  : this.getPalette().textSecondary
              )
              .border({
                width: 1,
                color: this.gitPanel.filterCurrentFileOnly
                  ? this.getPalette().accentPrimary
                  : this.getPalette().borderSubtle,
                radius: 5
              })
              .enabled(
                this.gitPanel.filterCurrentFileOnly ||
                  this.activeTabRelPath.length > 0
              )
              .animation(LOCAL_COLOR_ANIM)
              .onClick(() => {
                if (!this.gitPanel.filterCurrentFileOnly) {
                  this.getStore().toggleGitHistoryCurrentFileFilter();
                }
              })

            Blank()
          }
          .width('100%')

          if (this.isViewingNonHeadRef()) {
            Row({ space: 6 }) {
              Text(`当前查看引用: ${this.gitPanel.selectedRef}`)
                .fontSize(10)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.getPalette().badgeInPlaceText)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .layoutWeight(1)

              Button('回到 HEAD')
                .type(ButtonType.Normal)
                .height(22)
                .fontSize(10)
                .padding({ left: 6, right: 6 })
                .backgroundColor(this.getPalette().bgCard)
                .fontColor(this.getPalette().accentText)
                .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
                .onClick(() => {
                  this.getStore().selectGitViewingRef('HEAD');
                })
            }
            .width('100%')
            .padding({ left: 6, right: 6, top: 4, bottom: 4 })
            .backgroundColor(this.getPalette().badgeInPlaceBg)
            .borderRadius(4)
          }

          if (this.gitPanel.filterCurrentFileOnly) {
            Text(
              `文件筛选: ${
                this.gitPanel.filterRelPath.length > 0
                  ? this.gitPanel.filterRelPath
                  : this.activeTabRelPath
              }`
            )
              .fontSize(10)
              .fontColor(this.getPalette().textSecondary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .width('100%')
          }
        }
        .width('100%')
        .padding({ left: 8, right: 8, top: 6, bottom: 6 })
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

        if (
          this.gitPanel.commitsLoading &&
          this.gitPanel.commits.length === 0
        ) {
          Column({ space: 6 }) {
            SymbolGlyph($r('sys.symbol.clock'))
              .fontSize(20)
              .fontColor([this.getPalette().accentText])
            Text('正在加载提交历史...')
              .fontSize(12)
              .fontColor(this.getPalette().textSecondary)
          }
          .width('100%')
          .layoutWeight(1)
          .justifyContent(FlexAlign.Center)
          .alignItems(HorizontalAlign.Center)
        } else if (this.gitPanel.commits.length === 0) {
          Column({ space: 6 }) {
            Text(
              this.gitPanel.filterCurrentFileOnly
                ? '当前文件暂无相关提交记录'
                : this.gitPanel.repo.isUnborn
                  ? '当前仓库尚无初始提交'
                  : '未找到提交记录'
            )
              .fontSize(12)
              .fontColor(this.getPalette().textMuted)
              .textAlign(TextAlign.Center)
          }
          .width('100%')
          .layoutWeight(1)
          .padding(16)
          .justifyContent(FlexAlign.Center)
          .alignItems(HorizontalAlign.Center)
        } else {
          List() {
            ForEach(
              this.gitPanel.commits,
              (commit: GitCommitSummaryModel) => {
                ListItem() {
                  this.buildCommitListRow(commit);
                }
                .transition(createTreeRowExpandTransition())
              },
              (commit: GitCommitSummaryModel) => `c:${commit.oid}`
            )

            if (this.gitPanel.commitsHasMore) {
              ListItem() {
                Row() {
                  Button(
                    this.gitPanel.commitsLoading
                      ? '正在加载更多...'
                      : '加载更多提交'
                  )
                    .type(ButtonType.Normal)
                    .width('100%')
                    .height(32)
                    .fontSize(11)
                    .backgroundColor(this.getPalette().bgCard)
                    .fontColor(this.getPalette().accentText)
                    .border({
                      width: 1,
                      color: this.getPalette().borderSubtle,
                      radius: 6
                    })
                    .enabled(!this.gitPanel.commitsLoading)
                    .onClick(() => {
                      this.getStore().loadMoreGitCommits();
                    })
                }
                .width('100%')
                .padding(10)
              }
            }
          }
          .width('100%')
          .layoutWeight(1)
          .scrollBar(BarState.Auto)
          .contentEndOffset(this.safeBottomVp)
          .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
        }
      }
      .width('100%')
      .layoutWeight(1)
    }
  }

  @Builder
  private buildCompareSummaryView(summary: GitRefCompareSummaryModel) {
    Column() {
      Row({ space: 8 }) {
        Text(`共 ${summary.files.length} 个文件`)
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().textSecondary)
          .layoutWeight(1)

        Text(`+${summary.totalAdditions}`)
          .fontSize(11)
          .fontFamily('monospace')
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().diffAddText)

        Text(`-${summary.totalDeletions}`)
          .fontSize(11)
          .fontFamily('monospace')
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().diffDelText)
      }
      .width('100%')
      .padding({ left: 10, right: 10, top: 6, bottom: 6 })
      .backgroundColor(this.getPalette().bgRailAndTabbar)
      .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

      if (summary.files.length === 0) {
        Column({ space: 6 }) {
          SymbolGlyph($r('sys.symbol.checkmark'))
            .fontSize(22)
            .fontColor([this.getPalette().gitStatusAdded])
          Text('两个引用之间没有文件差异')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
        }
        .width('100%')
        .layoutWeight(1)
        .padding(16)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else {
        List() {
          ForEach(
            summary.files,
            (file: GitChangedFileItemModel, idx: number) => {
              ListItem() {
                this.buildChangedFileRow(
                  file,
                  () => {
                    this.getStore().openRefCompareFileDiff(file.path);
                  },
                  normalizeStatusBadge(file.status) !== 'D' &&
                    this.gitPanel.compareTargetRef.trim().length > 0
                    ? '快照'
                    : '',
                  () => {
                    const targetRef: string = this.gitPanel.compareTargetRef.trim();
                    if (
                      normalizeStatusBadge(file.status) !== 'D' &&
                      targetRef.length > 0
                    ) {
                      this.getStore().openGitBlobSnapshot(
                        targetRef,
                        file.path,
                        ''
                      );
                    }
                  }
                );
              }
              .transition(createTreeRowExpandTransition())
            },
            (file: GitChangedFileItemModel, idx: number) =>
              `cmp:${idx}:${file.path}:${file.status}:${file.additions}:${file.deletions}:${this.gitPanel.compareTargetRef.trim().length > 0}`
          )
        }
        .width('100%')
        .layoutWeight(1)
        .scrollBar(BarState.Auto)
        .contentEndOffset(this.safeBottomVp)
        .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
      }
    }
    .width('100%')
    .layoutWeight(1)
  }

  @Builder
  private buildCompareTabContent() {
    Column() {
      // Ref Inputs + Quick Chips
      Column({ space: 6 }) {
        Row({ space: 6 }) {
          Text('基准')
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .fontColor(
              !this.pickForTarget
                ? this.getPalette().accentText
                : this.getPalette().textSecondary
            )
            .width(26)

          TextInput({
            text: this.baseInputText,
            placeholder: '基准分支 / 标签 / 提交 OID'
          })
            .layoutWeight(1)
            .height(32)
            .fontSize(12)
            .placeholderFont({ size: 11 })
            .padding({ top: 4, bottom: 4, left: 8, right: 8 })
            .backgroundColor(this.getPalette().bgInput)
            .fontColor(this.getPalette().textPrimary)
            .placeholderColor(this.getPalette().textMuted)
            .border({
              width: 1,
              color: !this.pickForTarget
                ? this.getPalette().accentPrimary
                : this.getPalette().borderSubtle,
              radius: 5
            })
            .onFocus(() => {
              this.pickForTarget = false;
            })
            .onChange((val: string) => {
              this.baseInputText = val;
              this.getStore().setGitCompareRefs(val, this.targetInputText);
            })
            .onSubmit((_enterKey: EnterKeyType) => {
              this.triggerRunCompare();
            })
        }
        .width('100%')

        Row({ space: 6 }) {
          Text('目标')
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .fontColor(
              this.pickForTarget
                ? this.getPalette().accentText
                : this.getPalette().textSecondary
            )
            .width(26)

          TextInput({
            text: this.targetInputText,
            placeholder: '目标分支 / 标签 / 提交 OID'
          })
            .layoutWeight(1)
            .height(32)
            .fontSize(12)
            .placeholderFont({ size: 11 })
            .padding({ top: 4, bottom: 4, left: 8, right: 8 })
            .backgroundColor(this.getPalette().bgInput)
            .fontColor(this.getPalette().textPrimary)
            .placeholderColor(this.getPalette().textMuted)
            .border({
              width: 1,
              color: this.pickForTarget
                ? this.getPalette().accentPrimary
                : this.getPalette().borderSubtle,
              radius: 5
            })
            .onFocus(() => {
              this.pickForTarget = true;
            })
            .onChange((val: string) => {
              this.targetInputText = val;
              this.getStore().setGitCompareRefs(this.baseInputText, val);
            })
            .onSubmit((_enterKey: EnterKeyType) => {
              this.triggerRunCompare();
            })
        }
        .width('100%')

        // Quick-pick target toggle + Swap + Run Compare
        Row({ space: 6 }) {
          Button(this.pickForTarget ? '快选→目标' : '快选→基准')
            .type(ButtonType.Normal)
            .height(28)
            .fontSize(10)
            .padding({ left: 7, right: 7 })
            .backgroundColor(this.getPalette().accentPrimarySubtle)
            .fontColor(this.getPalette().accentText)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
            .animation(LOCAL_COLOR_ANIM)
            .onClick(() => {
              this.pickForTarget = !this.pickForTarget;
            })

          Button() {
            SymbolGlyph($r('sys.symbol.arrow_left_arrow_right'))
              .fontSize(13)
              .fontColor([this.getPalette().textPrimary])
          }
          .type(ButtonType.Normal)
          .width(32)
          .height(28)
          .padding(0)
          .backgroundColor(this.getPalette().bgCard)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
          .onClick(() => {
            this.triggerSwapCompareRefs();
          })

          Button(this.gitPanel.compareLoading ? '对比中...' : '开始对比')
            .type(ButtonType.Normal)
            .layoutWeight(1)
            .height(28)
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .backgroundColor(this.getPalette().accentPrimary)
            .fontColor('#FFFFFF')
            .borderRadius(5)
            .enabled(
              !this.gitPanel.compareLoading &&
                this.baseInputText.trim().length > 0 &&
                this.targetInputText.trim().length > 0
            )
            .onClick(() => {
              this.triggerRunCompare();
            })
        }
        .width('100%')

        // Quick-pick horizontal chips
        if (this.hasQuickCompareRefs()) {
          Scroll(this.compareChipScroller) {
            Row({ space: 5 }) {
              ForEach(
                this.buildQuickCompareRefs(),
                (chip: QuickCompareRefItem) => {
                  Button(chip.label)
                    .type(ButtonType.Normal)
                    .height(24)
                    .fontSize(10)
                    .padding({ left: 8, right: 8 })
                    .backgroundColor(this.getPalette().bgCard)
                    .fontColor(this.getPalette().textPrimary)
                    .border({
                      width: 1,
                      color: this.getPalette().borderSubtle,
                      radius: 12
                    })
                    .onClick(() => {
                      this.applyQuickCompareChip(chip.refValue);
                    })
                },
                (chip: QuickCompareRefItem) => chip.key
              )
            }
            .padding({ top: 2, bottom: 2 })
          }
          .scrollable(ScrollDirection.Horizontal)
          .scrollBar(BarState.Off)
          .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
          .width('100%')
        }
      }
      .width('100%')
      .padding({ left: 8, right: 8, top: 8, bottom: 8 })
      .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

      // Compare Result Body
      if (this.gitPanel.compareLoading) {
        Column({ space: 6 }) {
          SymbolGlyph($r('sys.symbol.clock'))
            .fontSize(20)
            .fontColor([this.getPalette().accentText])
          Text('正在计算引用差异...')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (this.gitPanel.compareSummary === null) {
        Column({ space: 6 }) {
          SymbolGlyph($r('sys.symbol.arrow_left_arrow_right'))
            .fontSize(22)
            .fontColor([this.getPalette().textMuted])
          Text('引用对比 (Ref vs Ref)')
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textSecondary)
          Text('点选上方分支/标签快捷芯片，或输入任意提交 OID 后点击「开始对比」。')
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
            .lineHeight(17)
        }
        .width('100%')
        .layoutWeight(1)
        .padding(18)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (!this.gitPanel.compareSummary.ok) {
        Column({ space: 6 }) {
          SymbolGlyph($r('sys.symbol.warning'))
            .fontSize(20)
            .fontColor([this.getPalette().bannerWarnText])
          Text(
            this.gitPanel.compareSummary.errorMessage.length > 0
              ? this.gitPanel.compareSummary.errorMessage
              : '引用对比失败，请确认基准与目标引用有效'
          )
            .fontSize(11)
            .fontColor(this.getPalette().textSecondary)
            .textAlign(TextAlign.Center)
            .lineHeight(16)
        }
        .width('100%')
        .layoutWeight(1)
        .padding(16)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else {
        this.buildCompareSummaryView(this.gitPanel.compareSummary);
      }
    }
    .width('100%')
    .layoutWeight(1)
  }

  build() {
    Column() {
      this.buildPanelHeader();

      if (
        !this.gitPanel.runtimeAvailable ||
        !this.gitPanel.repo.isGitRepo
      ) {
        this.buildNonRepoOrUnavailableState();
      } else {
        if (this.gitPanel.errorBanner.length > 0) {
          Row({ space: 6 }) {
            SymbolGlyph($r('sys.symbol.warning'))
              .fontSize(12)
              .fontColor([this.getPalette().bannerWarnText])
            Text(this.gitPanel.errorBanner)
              .fontSize(10)
              .fontColor(this.getPalette().bannerWarnText)
              .maxLines(2)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)
          }
          .width('100%')
          .padding({ left: 8, right: 8, top: 5, bottom: 5 })
          .backgroundColor(this.getPalette().bannerWarnBg)
          .border({ width: { bottom: 1 }, color: this.getPalette().bannerWarnBorder })
          .transition(createTopBannerTransition())
        }

        this.buildRepoOverviewBar();
        this.buildSubTabBar();

        if (this.gitPanel.activeSubTab === 'STATUS') {
          this.buildStatusTabContent();
        } else if (this.gitPanel.activeSubTab === 'HISTORY') {
          this.buildHistoryTabContent();
        } else {
          this.buildCompareTabContent();
        }
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.getPalette().bgSidebar)
  }
}

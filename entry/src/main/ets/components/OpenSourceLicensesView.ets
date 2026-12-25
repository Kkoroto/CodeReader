import {
  LOCAL_STATE_ANIM,
  createAccordionContentTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

interface ThirdPartyComponentItem {
  id: string;
  name: string;
  version: string;
  license: string;
  licenseIndex: number;
  details: string;
}

interface LicenseDocumentItem {
  id: string;
  title: string;
  spdxId: string;
  scopeSummary: string;
  fullText: string;
}

const MIT_LICENSE_FULL_TEXT: string = [
  'The MIT License (MIT)',
  '',
  'Copyright (c) 2018-2026 Tree-sitter Contributors / Max Brunsfeld',
  'Copyright (c) 2024-2026 Boshen & oxc Contributors (oxc / oxc_resolver)',
  'Copyright (c) 2020-2026 Sebastian Thiel & gitoxide Contributors (gix)',
  '',
  'Permission is hereby granted, free of charge, to any person obtaining a copy',
  'of this software and associated documentation files (the "Software"), to deal',
  'in the Software without restriction, including without limitation the rights',
  'to use, copy, modify, merge, publish, distribute, sublicense, and/or sell',
  'copies of the Software, and to permit persons to whom the Software is',
  'furnished to do so, subject to the following conditions:',
  '',
  'The above copyright notice and this permission notice shall be included in all',
  'copies or substantial portions of the Software.',
  '',
  'THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR',
  'IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,',
  'FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE',
  'AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER',
  'LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,',
  'OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE',
  'SOFTWARE.'
].join('\n');

const ZLIB_LICENSE_FULL_TEXT: string = [
  'The zlib/libpng License (Zlib)',
  '',
  'Copyright (c) 1995-2024 Jean-loup Gailly and Mark Adler (zlib)',
  'Copyright (c) 2010-2024 Nathan Moinvaziri & Contributors (minizip-ng)',
  '',
  "This software is provided 'as-is', without any express or implied",
  'warranty. In no event will the authors be held liable for any damages',
  'arising from the use of this software.',
  '',
  'Permission is granted to anyone to use this software for any purpose,',
  'including commercial applications, and to alter it and redistribute it',
  'freely, subject to the following restrictions:',
  '',
  '1. The origin of this software must not be misrepresented; you must not',
  '   claim that you wrote the original software. If you use this software',
  '   in a product, an acknowledgment in the product documentation would be',
  '   appreciated but is not required.',
  '2. Altered source versions must be plainly marked as such, and must not be',
  '   misrepresented as being the original software.',
  '3. This notice may not be removed or altered from any source distribution.'
].join('\n');

const APACHE_2_WITH_LLVM_EXCEPTION_FULL_TEXT: string = [
  'Apache License',
  'Version 2.0, January 2004',
  'http://www.apache.org/licenses/',
  '',
  'TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION',
  '',
  '1. Definitions.',
  '',
  '   "License" shall mean the terms and conditions for use, reproduction,',
  '   and distribution as defined by Sections 1 through 9 of this document.',
  '',
  '   "Licensor" shall mean the copyright owner or entity authorized by',
  '   the copyright owner that is granting the License.',
  '',
  '   "Legal Entity" shall mean the union of the acting entity and all',
  '   other entities that control, are controlled by, or are under common',
  '   control with that entity. For the purposes of this definition,',
  '   "control" means (i) the power, direct or indirect, to cause the',
  '   direction or management of such entity, whether by contract or',
  '   otherwise, or (ii) ownership of fifty percent (50%) or more of the',
  '   outstanding shares, or (iii) beneficial ownership of such entity.',
  '',
  '   "You" (or "Your") shall mean an individual or Legal Entity',
  '   exercising permissions granted by this License.',
  '',
  '   "Source" form shall mean the preferred form for making modifications,',
  '   including but not limited to software source code, documentation',
  '   source, and configuration files.',
  '',
  '   "Object" form shall mean any form resulting from mechanical',
  '   transformation or translation of a Source form, including but',
  '   not limited to compiled object code, generated documentation,',
  '   and conversions to other media types.',
  '',
  '   "Work" shall mean the work of authorship, whether in Source or',
  '   Object form, made available under the License, as indicated by a',
  '   copyright notice that is included in or attached to the work',
  '   (an example is provided in the Appendix below).',
  '',
  '   "Derivative Works" shall mean any work, whether in Source or Object',
  '   form, that is based on (or derived from) the Work and for which the',
  '   editorial revisions, annotations, elaborations, or other modifications',
  '   represent, as a whole, an original work of authorship. For the purposes',
  '   of this License, Derivative Works shall not include works that remain',
  '   separable from, or merely link (or bind by name) to the interfaces of,',
  '   the Work and Derivative Works thereof.',
  '',
  '   "Contribution" shall mean any work of authorship, including',
  '   the original version of the Work and any modifications or additions',
  '   to that Work or Derivative Works thereof, that is intentionally',
  '   submitted to Licensor for inclusion in the Work by the copyright owner',
  '   or by an individual or Legal Entity authorized to submit on behalf of',
  '   the copyright owner. For the purposes of this definition, "submitted"',
  '   means any form of electronic, verbal, or written communication sent',
  '   to the Licensor or its representatives, including but not limited to',
  '   communication on electronic mailing lists, source code control systems,',
  '   and issue tracking systems that are managed by, or on behalf of, the',
  '   Licensor for the purpose of discussing and improving the Work, but',
  '   excluding communication that is conspicuously marked or otherwise',
  '   designated in writing by the copyright owner as "Not a Contribution."',
  '',
  '   "Contributor" shall mean Licensor and any individual or Legal Entity',
  '   on behalf of whom a Contribution has been received by Licensor and',
  '   subsequently incorporated within the Work.',
  '',
  '2. Grant of Copyright License. Subject to the terms and conditions of',
  '   this License, each Contributor hereby grants to You a perpetual,',
  '   worldwide, non-exclusive, no-charge, royalty-free, irrevocable',
  '   copyright license to reproduce, prepare Derivative Works of,',
  '   publicly display, publicly perform, sublicense, and distribute the',
  '   Work and such Derivative Works in Source or Object form.',
  '',
  '3. Grant of Patent License. Subject to the terms and conditions of',
  '   this License, each Contributor hereby grants to You a perpetual,',
  '   worldwide, non-exclusive, no-charge, royalty-free, irrevocable',
  '   (except as stated in this section) patent license to make, have made,',
  '   use, offer to sell, sell, import, and otherwise transfer the Work,',
  '   where such license applies only to those patent claims licensable',
  '   by such Contributor that are necessarily infringed by their',
  '   Contribution(s) alone or by combination of their Contribution(s)',
  '   with the Work to which such Contribution(s) was submitted. If You',
  '   institute patent litigation against any entity (including a',
  '   cross-claim or counterclaim in a lawsuit) alleging that the Work',
  '   or a Contribution incorporated within the Work constitutes direct',
  '   or contributory patent infringement, then any patent licenses',
  '   granted to You under this License for that Work shall terminate',
  '   as of the date such litigation is filed.',
  '',
  '4. Redistribution. You may reproduce and distribute copies of the',
  '   Work or Derivative Works thereof in any medium, with or without',
  '   modifications, and in Source or Object form, provided that You',
  '   meet the following conditions:',
  '',
  '   (a) You must give any other recipients of the Work or',
  '       Derivative Works a copy of this License; and',
  '',
  '   (b) You must cause any modified files to carry prominent notices',
  '       stating that You changed the files; and',
  '',
  '   (c) You must retain, in the Source form of any Derivative Works',
  '       that You distribute, all copyright, patent, trademark, and',
  '       attribution notices from the Source form of the Work,',
  '       excluding those notices that do not pertain to any part of',
  '       the Derivative Works; and',
  '',
  '   (d) If the Work includes a "NOTICE" text file as part of its',
  '       distribution, then any Derivative Works that You distribute must',
  '       include a readable copy of the attribution notices contained',
  '       within such NOTICE file, excluding those notices that do not',
  '       pertain to any part of the Derivative Works, in at least one',
  '       of the following places: within a NOTICE text file distributed',
  '       as part of the Derivative Works; within the Source form or',
  '       documentation, if provided along with the Derivative Works; or,',
  '       within a display generated by the Derivative Works, if and',
  '       wherever such third-party notices normally appear. The contents',
  '       of the NOTICE file are for informational purposes only and',
  '       do not modify the License. You may add Your own attribution',
  '       notices within Derivative Works that You distribute, alongside',
  '       or as an addendum to the NOTICE text from the Work, provided',
  '       that such additional attribution notices cannot be construed',
  '       as modifying the License.',
  '',
  '   You may add Your own copyright statement to Your modifications and',
  '   may provide additional or different license terms and conditions',
  '   for use, reproduction, or distribution of Your modifications, or',
  '   for any such Derivative Works as a whole, provided Your use,',
  '   reproduction, and distribution of the Work otherwise complies with',
  '   the conditions stated in this License.',
  '',
  '5. Submission of Contributions. Unless You explicitly state otherwise,',
  '   any Contribution intentionally submitted for inclusion in the Work',
  '   by You to the Licensor shall be under the terms and conditions of',
  '   this License, without any additional terms or conditions.',
  '   Notwithstanding the above, nothing herein shall supersede or modify',
  '   the terms of any separate license agreement you may have executed',
  '   with Licensor regarding such Contributions.',
  '',
  '6. Trademarks. This License does not grant permission to use the trade',
  '   names, trademarks, service marks, or product names of the Licensor,',
  '   except as required for reasonable and customary use in describing the',
  '   origin of the Work and reproducing the content of the NOTICE file.',
  '',
  '7. Disclaimer of Warranty. Unless required by applicable law or',
  '   agreed to in writing, Licensor provides the Work (and each',
  '   Contributor provides its Contributions) on an "AS IS" BASIS,',
  '   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or',
  '   implied, including, without limitation, any warranties or conditions',
  '   of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A',
  '   PARTICULAR PURPOSE. You are solely responsible for determining the',
  '   appropriateness of using or redistributing the Work and assume any',
  '   risks associated with Your exercise of permissions under this License.',
  '',
  '8. Limitation of Liability. In no event and under no legal theory,',
  '   whether in tort (including negligence), contract, or otherwise,',
  '   unless required by applicable law (such as deliberate acts) or agreed',
  '   to in writing, shall any Contributor be liable to You for damages,',
  '   including any direct, indirect, special, incidental, or consequential',
  '   damages of any character arising as a result of this License or out',
  '   of the use or inability to use the Work (including but not limited to',
  '   damages for loss of goodwill, work stoppage, computer failure or',
  '   malfunction, or any and all other commercial damages or losses), even',
  '   if such Contributor has been advised of the possibility of such damages.',
  '',
  '9. Accepting Warranty or Additional Liability. While redistributing',
  '   the Work or Derivative Works thereof, You may choose to offer,',
  '   and charge a fee for, acceptance of support, warranty, indemnity,',
  '   or other liability obligations and/or rights consistent with this',
  '   License. However, in accepting such obligations, You may act only',
  '   on Your own behalf and on Your sole responsibility, not on behalf',
  '   of any other Contributor, and only if You agree to indemnify,',
  '   defend, and hold each Contributor harmless for any liability',
  '   incurred by, or claims asserted against, such Contributor by reason',
  '   of your accepting any such warranty or additional liability.',
  '',
  'END OF TERMS AND CONDITIONS',
  '',
  'APPENDIX: How to apply the Apache License to your work.',
  '',
  '   To apply the Apache License to your work, attach the following',
  '   boilerplate notice, with the fields enclosed by brackets "[]"',
  '   replaced with your own identifying information. (Don\'t include',
  '   the brackets!)  The text should be enclosed in the appropriate',
  '   comment syntax for the file format. We also recommend that a',
  '   file or class name and description of purpose be included on the',
  '   same "printed page" as the copyright notice for easier',
  '   identification within third-party archives.',
  '',
  'Copyright [yyyy] [name of copyright owner]',
  '',
  'Licensed under the Apache License, Version 2.0 (the "License");',
  'you may not use this file except in compliance with the License.',
  'You may obtain a copy of the License at',
  '',
  '    http://www.apache.org/licenses/LICENSE-2.0',
  '',
  'Unless required by applicable law or agreed to in writing, software',
  'distributed under the License is distributed on an "AS IS" BASIS,',
  'WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.',
  'See the License for the specific language governing permissions and',
  'limitations under the License.',
  '',
  '==============================================================================',
  'LLVM Exceptions to the Apache 2.0 License',
  '==============================================================================',
  '',
  'As an exception, if, as a result of your compiling your source code, portions',
  'of this Software are embedded into an Object form of such source code, you',
  'may redistribute such embedded portions in such Object form without complying',
  'with the conditions of Sections 4(a), 4(b) and 4(d) of the License.',
  '',
  'In addition, if you combine or link compiled forms of this Software with',
  'work (including software) licensed under the GPLv2 (or any later version),',
  'and if you distribute the combined work, you may omit the terms of Section 4(c)',
  'of the License to the extent necessary to allow distribution under the GPLv2',
  '(or any later version).'
].join('\n');

const SQLITE_PUBLIC_DOMAIN_TEXT: string = [
  'SQLite Public Domain Dedication',
  '',
  'The author disclaims copyright to this source code.  In place of',
  'a legal notice, here is a blessing:',
  '',
  '   May you do good and not evil.',
  '   May you find forgiveness for yourself and forgive others.',
  '   May you share freely, never taking more than you give.',
  '',
  'All of the code and documentation in SQLite has been dedicated to the',
  'public domain by the authors. All code authors, and representatives of',
  'the companies they work for, have signed affidavits dedicating their',
  'contributions to the public domain and originals of those signed',
  'affidavits are stored in a firesafe in Charlotte, North Carolina.'
].join('\n');

const COMPONENT_INVENTORY: Array<ThirdPartyComponentItem> = [
  {
    id: 'tree-sitter',
    name: 'Tree-sitter + 11 语言语法解析器',
    version: 'v0.27.3',
    license: 'MIT License',
    licenseIndex: 0,
    details: 'tree-sitter-gdscript, tree-sitter-c-sharp, tree-sitter-json, tree-sitter-json5, tree-sitter-c, tree-sitter-cpp, tree-sitter-java, tree-sitter-python, tree-sitter-rust, tree-sitter-javascript, tree-sitter-typescript (含 TSX)'
  },
  {
    id: 'sqlite',
    name: 'SQLite',
    version: '3.55.0',
    license: 'Public Domain',
    licenseIndex: 3,
    details: '持久化本地符号索引库（FTS5 全文检索与项目级符号数据库）'
  },
  {
    id: 'minizip-ng',
    name: 'minizip-ng & zlib',
    version: 'bundled',
    license: 'Zlib License',
    licenseIndex: 1,
    details: '未加密 .zip 源码归档流式安全解压与校验（含 Zip Slip / 炸弹防护）'
  },
  {
    id: 'llvm-libclang',
    name: 'LLVM / libclang',
    version: '19.1.7',
    license: 'Apache-2.0 WITH LLVM-exception',
    licenseIndex: 2,
    details: 'C / C++ 编译期精准语义符号提取与索引辅助（可选/静态工具链组件）'
  },
  {
    id: 'oxc',
    name: 'oxc & oxc_resolver',
    version: '0.164.0 / 11.25.1',
    license: 'MIT License',
    licenseIndex: 0,
    details: 'JavaScript / TypeScript / TSX 高性能模块解析与前端工程引用解析支持'
  },
  {
    id: 'gitoxide',
    name: 'gitoxide (gix)',
    version: 'v0.70',
    license: 'MIT OR Apache-2.0',
    licenseIndex: 0,
    details: '纯离线只读本地 Git 仓库引擎（提交日志、分支/标签、Unified Diff、工作区变更检测，零网络与零写盘）'
  }
];

const LICENSE_DOCUMENTS: Array<LicenseDocumentItem> = [
  {
    id: 'mit',
    title: 'MIT License',
    spdxId: 'MIT',
    scopeSummary: '适用于 Tree-sitter (v0.27.3)、11 种语言语法解析器、oxc (0.164.0)、oxc_resolver (11.25.1) 与 gitoxide / gix (v0.70)',
    fullText: MIT_LICENSE_FULL_TEXT
  },
  {
    id: 'zlib',
    title: 'Zlib License',
    spdxId: 'Zlib',
    scopeSummary: '适用于 minizip-ng 与 zlib 压缩解压组件',
    fullText: ZLIB_LICENSE_FULL_TEXT
  },
  {
    id: 'apache2-llvm',
    title: 'Apache License 2.0 (含 LLVM-exception)',
    spdxId: 'Apache-2.0 / Apache-2.0 WITH LLVM-exception',
    scopeSummary: '适用于 LLVM / libclang (19.1.7) 与 gitoxide / gix (v0.70，Apache-2.0 部分)',
    fullText: APACHE_2_WITH_LLVM_EXCEPTION_FULL_TEXT
  },
  {
    id: 'sqlite-pd',
    title: 'SQLite Public Domain Dedication',
    spdxId: 'blessing / Public Domain',
    scopeSummary: '适用于 SQLite (3.55.0)',
    fullText: SQLITE_PUBLIC_DOMAIN_TEXT
  }
];

@Component
export struct OpenSourceLicensesView {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @State expandedLicenseIndex: number = -1;

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  @Builder
  private buildComplianceHeaderCard() {
    Column({ space: 10 }) {
      Row({ space: 10 }) {
        SymbolGlyph($r('sys.symbol.info_circle'))
          .fontSize(22)
          .fontColor([this.getPalette().accentText])
        Column({ space: 2 }) {
          Text('CodeReader v1.1.2')
            .fontSize(17)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
          Text('纯离线 · 双层物理只读 · 11 语言源码阅读工作台 · 0 网络权限 · 0 GPL/AGPL 开源合规声明')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
            .lineHeight(18)
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')

      Flex({ wrap: FlexWrap.Wrap }) {
        Text('零网络权限 (Offline-Only)')
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().badgeInPlaceText)
          .padding({ left: 8, right: 8, top: 4, bottom: 4 })
          .margin({ right: 8, bottom: 4 })
          .backgroundColor(this.getPalette().badgeInPlaceBg)
          .borderRadius(6)

        Text('零 GPL / AGPL 传染性依赖')
          .fontSize(11)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().badgeSandboxText)
          .padding({ left: 8, right: 8, top: 4, bottom: 4 })
          .margin({ bottom: 4 })
          .backgroundColor(this.getPalette().badgeSandboxBg)
          .borderRadius(6)
      }
      .width('100%')

      Text('以下全部第三方开源组件清单与完整许可证法律文本均内嵌打包于本地应用二进制/资源中，支持完全断网状态下离线查阅与审计。')
        .fontSize(12)
        .fontColor(this.getPalette().textSecondary)
        .lineHeight(18)
        .width('100%')
    }
    .width('100%')
    .padding(16)
    .backgroundColor(this.getPalette().bannerInfoBg)
    .border({ width: 1, color: this.getPalette().bannerInfoBorder, radius: 10 })
  }

  @Builder
  private buildDeveloperInfoCard() {
    Column({ space: 10 }) {
      Row() {
        Text('开发者信息')
          .fontSize(14)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
        Blank()
        Text('Developer & Contact')
          .fontSize(11)
          .fontColor(this.getPalette().textMuted)
      }
      .width('100%')

      Column({ space: 8 }) {
        Row({ space: 10 }) {
          Text('开发者')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
            .width(68)
          Text('吴晗')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
            .layoutWeight(1)
            .copyOption(CopyOptions.LocalDevice)
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Divider().color(this.getPalette().borderSubtle)

        Row({ space: 10 }) {
          Text('常用昵称')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
            .width(68)
          Text('koroto')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
            .layoutWeight(1)
            .copyOption(CopyOptions.LocalDevice)
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        Divider().color(this.getPalette().borderSubtle)

        Row({ space: 10 }) {
          Text('联系邮箱')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
            .width(68)
          Text('asd2435092963@petalmail.com')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontFamily('monospace')
            .fontColor(this.getPalette().textPrimary)
            .layoutWeight(1)
            .copyOption(CopyOptions.LocalDevice)
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)
      }
      .width('100%')
      .padding(12)
      .backgroundColor(this.getPalette().bgInput)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
    }
    .width('100%')
    .padding(16)
    .backgroundColor(this.getPalette().bgCard)
    .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })
  }

  @Builder
  private buildComponentInventoryCard() {
    Column({ space: 10 }) {
      Row() {
        Text(`内置第三方开源组件清单 (${COMPONENT_INVENTORY.length})`)
          .fontSize(14)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
        Blank()
        Text('点击许可标签展开全文')
          .fontSize(11)
          .fontColor(this.getPalette().textMuted)
      }
      .width('100%')

      ForEach(COMPONENT_INVENTORY, (comp: ThirdPartyComponentItem) => {
        Column({ space: 6 }) {
          Row({ space: 8 }) {
            Text(comp.name)
              .fontSize(13)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().textPrimary)
              .layoutWeight(1)

            Text(comp.version)
              .fontSize(11)
              .fontFamily('monospace')
              .fontColor(this.getPalette().textSecondary)
              .padding({ left: 6, right: 6, top: 2, bottom: 2 })
              .backgroundColor(this.getPalette().bgCard)
              .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          Row() {
            Text(comp.license)
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().accentText)
              .padding({ left: 8, right: 8, top: 3, bottom: 3 })
              .backgroundColor(this.getPalette().accentPrimarySubtle)
              .borderRadius(4)
              .onClick(() => {
                this.expandedLicenseIndex = comp.licenseIndex;
              })
          }
          .width('100%')

          Text(comp.details)
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
            .lineHeight(17)
            .width('100%')
        }
        .width('100%')
        .padding(12)
        .backgroundColor(this.getPalette().bgInput)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
      }, (comp: ThirdPartyComponentItem) => comp.id)
    }
    .width('100%')
    .padding(16)
    .backgroundColor(this.getPalette().bgCard)
    .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })
  }

  @Builder
  private buildLicenseTextCards() {
    Column({ space: 10 }) {
      Row() {
        Text(`完整开源许可证文本 (${LICENSE_DOCUMENTS.length})`)
          .fontSize(14)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
        Blank()
        Text('Unabridged Offline Legal Texts')
          .fontSize(11)
          .fontColor(this.getPalette().textMuted)
      }
      .width('100%')

      ForEach(LICENSE_DOCUMENTS, (docItem: LicenseDocumentItem, index: number) => {
        Column({ space: 0 }) {
          Row({ space: 10 }) {
            SymbolGlyph($r('sys.symbol.chevron_right'))
              .fontSize(13)
              .fontColor([this.getPalette().accentText])
              .width(14)
              .rotate({ angle: this.expandedLicenseIndex === index ? 90 : 0 })
              .animation(LOCAL_STATE_ANIM)

            Column({ space: 2 }) {
              Text(docItem.title)
                .fontSize(13)
                .fontWeight(FontWeight.Bold)
                .fontColor(this.getPalette().textPrimary)
              Text(docItem.scopeSummary)
                .fontSize(11)
                .fontColor(this.getPalette().textSecondary)
                .lineHeight(16)
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)

            Text(docItem.spdxId)
              .fontSize(11)
              .fontFamily('monospace')
              .fontColor(this.getPalette().textMuted)
          }
          .width('100%')
          .padding(14)
          .onClick(() => {
            this.expandedLicenseIndex = (this.expandedLicenseIndex === index) ? -1 : index;
          })

          if (this.expandedLicenseIndex === index) {
            Column() {
              Text(docItem.fullText)
                .fontSize(11)
                .fontFamily('monospace')
                .fontColor(this.getPalette().codeText)
                .lineHeight(17)
                .width('100%')
            }
            .width('100%')
            .padding({ left: 14, right: 14, top: 10, bottom: 14 })
            .backgroundColor(this.getPalette().bgInput)
            .border({
              width: { top: 1, bottom: 0, left: 0, right: 0 },
              color: this.getPalette().borderSubtle
            })
            .transition(createAccordionContentTransition())
          }
        }
        .width('100%')
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })
        .clip(true)
      }, (docItem: LicenseDocumentItem) => docItem.id)
    }
    .width('100%')
  }

  build() {
    Column({ space: 14 }) {
      this.buildComplianceHeaderCard();
      this.buildDeveloperInfoCard();
      this.buildComponentInventoryCard();
      this.buildLicenseTextCards();
    }
    .width('100%')
  }
}

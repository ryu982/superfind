<p align="center">
  <img src="res/banner.svg" width="100%" alt="SuperFind · Windows 파일 검색">
</p>

<h3 align="center">PC와 가상 드라이브의 파일을 한 번에 찾으세요</h3>

<p align="center">
  Windows 탐색기에 연결한 Google Drive, NAVER WORKS Drive, 네트워크 공유 폴더까지<br>
  파일명과 경로로 검색합니다. 문서 본문은 검색하지 않습니다.
</p>

<p align="center">
  <a href="https://github.com/ryu982/superfind/releases/download/v1.5.0/SuperFind-Setup-1.5.0-x64.exe"><strong>↓ Windows x64 설치 파일</strong></a>　·　
  <a href="https://github.com/ryu982/superfind/releases/download/v1.5.0/SuperFind.exe">무설치 실행 파일</a>　·　
  <a href="https://github.com/ryu982/superfind/releases/download/v1.5.0/sf.exe">명령줄 도구</a>　·　
  <a href="https://github.com/ryu982/superfind/releases/tag/v1.5.0">v1.5.0 릴리스 노트</a>
</p>

---

## 빠른시작 (단축키)

설치형에는 명령줄 도구 `sf.exe`가 포함됩니다. 설치할 때 시작 메뉴와 바탕화면 바로가기, Windows 시작 시 자동 실행, 명령줄 도구의 PATH 등록 여부를 선택할 수 있습니다.

1. SuperFind를 실행합니다. 창이 보이지 않으면 **Ctrl + Shift + F**를 눌러 시스템 트레이에 있는 검색창을 엽니다.
2. 검색창에 `계약서 ext:hwp;hwpx;pdf !초안`을 입력해 보세요. 이름에 ‘계약서’가 들어간 한글·PDF 파일 중 ‘초안’이 들어간 파일은 제외됩니다. 처음에는 파일 목록을 만드는 동안 검색 결과가 늘어납니다.
3. 결과를 선택하고 **Enter**를 누르면 파일이 열립니다. **Ctrl + Enter**를 누르면 탐색기에서 해당 파일의 위치를 확인할 수 있습니다.

폴더 이름만 기억난다면 **전체 경로**를 켜고 검색하세요. 예를 들어 `산재 ext:pdf`를 입력하면 파일명에 ‘산재’가 없어도 ‘산재’ 폴더 아래의 PDF를 찾을 수 있습니다.

## Windows에서 설치나 실행이 차단될 때

먼저 [SuperFind 공식 릴리스](https://github.com/ryu982/superfind/releases)에서 받은 파일인지 확인하세요. 설치 파일은 `SuperFind-Setup-버전-x64.exe`, 무설치 파일은 `SuperFind.exe`입니다.

> [!WARNING]
> **“Windows의 PC 보호”가 표시될 때**: Microsoft Defender SmartScreen에서 **추가 정보**를 눌러 앱 이름과 게시자를 확인하세요. 출처와 파일을 신뢰할 수 있고 악성코드 탐지 경고가 없다면 **실행**을 선택하세요.

> [!CAUTION]
> **Defender가 위협을 감지하거나 파일을 격리했을 때**: 실행을 중단하고 **Windows 보안 → 바이러스 및 위협 방지 → 보호 기록**에서 탐지 이름을 확인하세요. 파일을 복원하거나 예외로 등록하지 말고, 버전과 탐지 이름을 [이슈](https://github.com/ryu982/superfind/issues)에 알려 주세요.
>
> **실행 버튼이 없거나 조직에서 차단했을 때**: 보안 기능을 끄지 마세요. 회사나 학교 PC라면 관리자에게 공식 릴리스 링크와 경고 문구를 전달해 설치 승인을 요청하세요.

## 검색 예시

| 찾으려는 항목 | 검색어 |
| --- | --- |
| 가상 드라이브에 있는 근로계약서 | `virtual: 근로계약서` |
| 로컬 드라이브에서 오늘 수정한 엑셀 파일 | `local: ext:xlsx dm:today` |
| G 드라이브에서 이름에 ‘보고서’와 ‘2026’이 모두 들어간 PDF | `G: 보고서 2026 ext:pdf` |
| 이름에 ‘위험성평가’ 또는 ‘안전점검’이 들어간 항목 | `위험성평가 \| 안전점검` |
| 이름에 ‘최종 보고서’가 띄어쓰기 그대로 들어간 파일 | `file: "최종 보고서"` |
| 이름에 ‘현장사진’이 들어간 폴더 | `folder: 현장사진` |
| 100MB보다 큰 동영상 파일 | `video: size:>100mb` |

<details>
<summary>검색 조건 더 보기</summary>

- `*`는 글자 수에 관계없이, `?`는 한 글자에 일치합니다. 예를 들어 `report_202?.xlsx`로 `report_2025.xlsx`와 `report_2026.xlsx`를 함께 찾습니다.
- `doc:`, `pic:`, `video:`, `audio:`, `zip:`, `code:`로 파일 종류를 지정합니다.
- `dm:>=2026-01-01`은 해당 날짜부터 수정한 항목을, `size:10kb..5mb`는 지정한 크기 범위의 파일을 찾습니다.
- `cloud:`는 Windows에서 오프라인 또는 필요할 때 불러오는 항목으로 표시한 결과를 찾습니다. 가상 드라이브에 있는 항목을 모두 찾을 때는 `virtual:`을 사용합니다.
- `regex:^report_.*\.pdf$`처럼 간단한 정규표현식도 사용할 수 있습니다.

</details>

## 자주 쓰는 단축키

| 단축키 | 동작 |
| --- | --- |
| <kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>F</kbd> | 어디서나 검색창 열기/숨기기 (다른 앱 단축키 충돌 시 저수준 키보드 후크 자동 폴백 지원) |
| <kbd>Enter</kbd> / <kbd>Ctrl</kbd> + <kbd>Enter</kbd> | 파일 열기 / 파일 위치 열기 |
| <kbd>Ctrl</kbd> + <kbd>C</kbd> / <kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>C</kbd> | 파일 복사 / 전체 경로 복사 |
| <kbd>Esc</kbd> | 검색어 지우기, 한 번 더 누르면 트레이로 숨기기 |
| <kbd>Ctrl</kbd> + <kbd>+</kbd> / <kbd>-</kbd> / <kbd>0</kbd> | 화면·메뉴·리본·아이콘 확대 / 축소 / 기본 크기 (70%~200%, <kbd>Ctrl</kbd>+휠 지원) |
| <kbd>Ctrl</kbd> + <kbd>,</kbd> | 환경설정 열기 |
| <kbd>Ctrl</kbd> + <kbd>Q</kbd> | 완전히 종료 (대기 중인 업데이트가 있으면 진행률 창 표시 후 적용) |
| <kbd>F1</kbd> / <kbd>F5</kbd> | 검색 도움말 열기 / 전체 색인 다시 만들기 |

## 사용 팁

<details>
<summary>검색 결과를 CSV로 저장하려면</summary>

**파일 → 검색 결과 CSV로 내보내기**를 선택하면 이름, 경로, 크기, 수정한 날짜, 드라이브 구분을 표로 저장합니다.

</details>

<details>
<summary>자동 업데이트와 실행 설정을 변경하려면</summary>

SuperFind는 실행할 때와 이후 6시간마다 GitHub에서 새 릴리스를 확인하고, SHA-256 검증을 거쳐 백그라운드에 준비합니다. PowerShell·배치 스크립트 없이 100% 네이티브 Win32 자가 업데이터 헬퍼로 안전하게 교체하며, 종료(`Ctrl + Q`) 또는 **도움말 → 업데이트 적용 및 재실행** 시 최상단 진행률 창과 실제 PE 버전(`version.dll`) 검증을 거쳐 완료합니다. 설치 중 아이콘을 다시 클릭해도 충돌 없이 완료 즉시 새 버전이 실행됩니다.

**환경설정**에서 자동 업데이트 확인을 끄거나 호출 단축키, 시작 방식, 색인에서 제외할 폴더를 바꿀 수 있습니다. 직접 업데이트하려면 **도움말 → 업데이트 확인**을 선택합니다.

프로그램을 완전히 종료하려면 **파일 → 완전히 종료**(`Ctrl + Q`)를 선택합니다.

</details>

<details>
<summary>드라이브나 파일이 보이지 않을 때</summary>

1. Windows 탐색기에서 해당 드라이브나 공유 폴더가 열리는지 확인합니다. 클라우드 서비스는 PC에 연결된 경로를 통해 검색합니다.
2. 드라이브 문자가 없는 공유 폴더는 **색인 → 가상/네트워크 폴더 경로 추가**에서 직접 선택합니다.
3. 파일을 옮기거나 드라이브를 다시 연결한 뒤에도 결과가 바뀌지 않으면 **F5**로 전체 색인을 다시 만듭니다.

</details>

## 명령줄에서 검색하기

`sf.exe`가 있는 폴더에서 PowerShell을 열고 실행합니다. 기본 출력은 최대 50개입니다.

```powershell
.\sf.exe --drives
.\sf.exe --virtual "보고서 ext:pdf"
.\sf.exe --limit 10 "계약서 ext:hwp;hwpx !초안"
```

`--reindex`는 전체 색인을 다시 만들어 저장하고, `--bench`는 색인과 검색 성능을 측정합니다.

## 동작 원리와 빌드

SuperFind는 C11과 Win32 API로 작성했습니다. 일반 권한에서는 폴더를 병렬로 읽어 색인을 만듭니다. 관리자 권한으로 실행하면 지원되는 로컬 NTFS 드라이브에서 MFT와 USN 저널을 이용해 파일 목록을 읽습니다. 가상 드라이브에서는 폴더 목록과 파일 정보를 읽습니다.

색인은 `%LOCALAPPDATA%\SuperFind\SuperFind.db`에 저장해 다음 실행 때 다시 사용합니다. 무설치형도 같은 위치에 색인을 저장합니다.

Windows에서 Visual Studio C++ Build Tools와 Windows SDK를 설치한 뒤 프로젝트 최상위 폴더에서 필요한 명령을 실행합니다.

| 명령 | 생성 파일 |
| --- | --- |
| `build.bat` | `SuperFind.exe`, `sf.exe` |
| `build_installer.bat` | 실행 파일과 설치 프로그램 `dist\SuperFind-Setup-1.5.0-x64.exe` |

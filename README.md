# TamaPoke v3.110.7 — 신규 GitHub 저장소용 전체 소스

기준: 사용자가 제공한 v3.110.5 전체 소스 + v3.110.7 Egg Art 패치. 기존 저장소나 이전 알 패치가 필요하지 않습니다.

## 신규 저장소 만들기 (Windows)

1. ZIP을 풀고 `TamaPoke` 폴더에 들어갑니다. 이 폴더가 저장소 루트입니다. `TamaPoke.ino`, `egg_themes.h`, `.github/workflows/main.yml`, `tools`가 같은 루트에 있어야 합니다.
2. GitHub에서 빈 저장소를 만듭니다. 예시 이름 `TamaPoke`. README, .gitignore, 라이선스 자동 추가는 선택하지 않습니다. Pages를 사용하려면 해당 저장소의 공개 범위와 GitHub 플랜에서 Pages가 지원되어야 합니다. 제3자 자료 공개 권한을 먼저 확인하세요.
3. Git이 설치된 PC의 PowerShell에서 압축을 푼 TamaPoke 폴더를 열고 다음을 실행합니다. URL은 실제 새 저장소의 HTTPS 주소로 바꿉니다. 브라우저 인증이 나오면 로그인합니다.

```powershell
git init -b main
git add --all
git commit -m "Initial TamaPoke v3.110.7"
git remote add origin https://github.com/YOUR-ID/TamaPoke.git
git push -u origin main
```

GitHub Desktop을 사용한다면 같은 로컬 폴더를 Git 저장소로 초기화한 뒤 Publish repository로 올려도 됩니다. ZIP 파일 자체를 GitHub에 올리는 방식은 동작하지 않습니다. 웹 일괄 업로드보다 Git 또는 GitHub Desktop을 권장합니다(숨김 폴더와 많은 파일 보존).

## Actions와 Pages 설정

- 저장소 Settings → Pages → Build and deployment → Source → GitHub Actions.
- Settings → Actions → General에서 Actions를 허용하고 필요한 경우 Workflow permissions에서 Read and write permissions를 선택합니다. 조직 정책에 따라 변경이 제한될 수 있습니다.
- Actions 탭에서 `TamaPoke PMDCatalog - Reserved Species Guard + Training Rewards + Stability + GitHub Pages` 선택 → Run workflow → main → Run workflow.
- workflow가 성공하면 마지막 Summary에 표시된 Pages URL을 Chrome 또는 Edge에서 열고 3.110.7인지 확인합니다. ESP32를 연결해 **세이브 유지 업데이트**만 선택합니다. 알은 펌웨어 내장이라 SD 업데이트가 필요하지 않습니다.
- Pages 또는 Release 단계가 실패해도 펌웨어 컴파일 및 HTML 생성 단계가 성공했다면 해당 실행의 Artifacts에서 `TamaPoke-firmware-and-installer`를 내려받을 수 있습니다. 내부 `index.html`은 기존 ESP Web Tools 기반 설치기입니다. 인터넷 연결이 필요하며 로컬 파일 실행이 제한되면 Pages 또는 localhost에서 열어야 합니다. ZIP에 들어 있는 원본 `TamaPoke-KO-OneClick-Installer.html`은 빌드용 템플릿으로, 새 펌웨어가 아직 포함되지 않습니다.

## 포함 내용과 제한

- 29종 알 / 232프레임 / 40×40 / RGB565 4bpp, 압축·복원, 균열 및 부화 연출 포함.
- 전체 소스, 알 헤더, 검증 스크립트, Actions 설정 및 설치기 템플릿 포함. 기존 세이브 구조 및 게임 로직 유지.
- 기존 workflow는 PMDCollab, PokeAPI 및 검수된 기본 스프라이트 팩을 외부에서 가져옵니다. 네트워크 및 해당 외부 저장소의 접근 가능 여부에 의존합니다. 원본 BIN과 별도 개인용 Digimon SD 스프라이트 팩은 포함하지 않습니다. 기존 SD 카드는 유지하세요.
- 전체 ESP32 컴파일/실기 실행은 이 환경에서 검증하지 못했습니다. 앱 파티션(3MB) 크기 검증은 기존 Arduino 빌드에서 수행됩니다. 빌드 실패 시 첫 번째 실패 단계 및 컴파일 오류 로그를 확인하세요.
- `GITHUB_WORKFLOW_COPY.txt`는 `.github/workflows/main.yml`과 동일한 복사용 사본입니다. 두 파일은 항상 함께 수정해야 합니다.

# TamaPoke v3.112.14 — 1.75인치 원형 AMOLED 육성 간소화

최신 변경 사항과 적용 순서는 [UPDATE_v3.112.14_KO.md](UPDATE_v3.112.14_KO.md)를 먼저 읽어 주세요. 이전 안정화 내용은 [UPDATE_v3.111.4_KO.md](UPDATE_v3.111.4_KO.md)에 보존했습니다.

XA, XB, XC, XD를 개별 알과 진화 루트로 선택할 수 있습니다.

| 알 선택 | 유년기 I → II | 도감 슬롯 |
| --- | --- | --- |
| DMX XA | 풋치몬 → 토코몬 X | 30 |
| DMX XB | 풋치몬 → 토코몬 X | 30 |
| DMX XC | 키몬 → 야몬 | 44 |
| DMX XD | 키몬 → 야몬 | 44 |

DXRP의 네 알 도트를 TamaPoke 40×40 프레임에 적용했습니다. 일반 진화는 같은 버전 안에서 이어집니다. 유년기 I부터 필요한 기본 레벨은 2, 5, 12, 25, 45이며 상위 형태로 이어지는 일부 궁극체에는 Lv.60을 적용했습니다.

- 가장 높은 공격·방어·스피드·체력 훈련치로 일반 진화 분기를 고릅니다. 다섯 번째 분기가 있으면 네 훈련치를 같은 양수로 맞췄을 때 균형 분기가 선택됩니다. XC와 XD에서 같은 디지몬을 얻는 일부 중복 경로를 줄였고, 각 버전의 전체 도감 슬롯을 얻을 수 있습니다.
- XB의 메기드라몬 X는 Lv.60에 듀크몬 X로 이어집니다. 원본 연결은 Digital Monster X Ver.1 진화표에서 확인했습니다. [Digital Monster X Ver.1 진화표](https://humulos.com/digimon/dmx/)
- 오메가몬 X는 XA 워그레이몬 X와 XB 메탈가루루몬 X를 재료로 조그레스합니다. 현재 디지몬과 상대 육성 기록의 기준은 Lv.55이며, 상대 야생 재료도 인정됩니다. 결과는 현재 디지몬의 버전 도감에 등록됩니다.
- 합본을 쓰던 세이브의 종 ID는 이어 사용할 수 있습니다. 기존 합본 알을 불러오면 XA/XB는 XA로, XC/XD는 XC로 이어집니다. 공통 종의 XB·XD 도감 슬롯을 마련하기 위해 새 ID 563–605를 사용했습니다.
- 별도로 만든 DMX SD 팩에는 새 펌웨어에 맞춘 파일 148개가 필요합니다. 이 소스 ZIP에는 개인용 SD 도트가 포함되지 않습니다. 폴더 안의 파일을 microSD 최상위 `digimon`에 복사합니다. SD 팩의 진화도와 CSV에서 버전별 조건을 확인할 수 있습니다.

## 신규 저장소 만들기 (Windows)

1. ZIP을 풀고 `TamaPoke` 폴더에 들어갑니다. 이 폴더가 저장소 루트입니다. `TamaPoke.ino`, `egg_themes.h`, `.github/workflows/main.yml`, `tools`가 같은 루트에 있어야 합니다.
2. GitHub에서 빈 저장소를 만듭니다. 예시 이름 `TamaPoke`. README, .gitignore, 라이선스 자동 추가는 선택하지 않습니다. Pages를 사용하려면 해당 저장소의 공개 범위와 GitHub 플랜에서 Pages가 지원되어야 합니다. 제3자 자료 공개 권한을 먼저 확인하세요.
3. Git이 설치된 PC의 PowerShell에서 압축을 푼 TamaPoke 폴더를 열고 다음을 실행합니다. URL은 실제 새 저장소의 HTTPS 주소로 바꿉니다. 브라우저 인증이 나오면 로그인합니다.

```powershell
git init -b main
git add --all
git commit -m "Initial TamaPoke v3.112.14"
git remote add origin https://github.com/YOUR-ID/TamaPoke.git
git push -u origin main
```

GitHub Desktop을 사용한다면 같은 로컬 폴더를 Git 저장소로 초기화한 뒤 Publish repository로 올려도 됩니다. ZIP 파일 자체를 GitHub에 올리는 방식은 동작하지 않습니다. 웹 일괄 업로드보다 Git 또는 GitHub Desktop을 권장합니다(숨김 폴더와 많은 파일 보존).

## Actions와 Pages 설정

- 저장소 Settings → Pages → Build and deployment → Source → GitHub Actions.
- Settings → Actions → General에서 Actions를 허용하고 필요한 경우 Workflow permissions에서 Read and write permissions를 선택합니다. 조직 정책에 따라 변경이 제한될 수 있습니다.
- Actions 탭에서 `TamaPoke PMDCatalog - Reserved Species Guard + Training Rewards + Stability + GitHub Pages` 선택 → Run workflow → main → Run workflow.
- workflow가 성공하면 마지막 Summary에 표시된 Pages URL을 Chrome 또는 Edge에서 열고 3.112.14인지 확인합니다. ESP32를 연결해 **세이브 유지 업데이트**만 선택합니다. 알 도트는 펌웨어에 내장되어 있습니다. 디지몬 도트는 DMX SD 팩을 복사하면 표시됩니다.
- Pages 또는 Release 단계가 실패해도 펌웨어 컴파일 및 HTML 생성 단계가 성공했다면 해당 실행의 Artifacts에서 `TamaPoke-firmware-and-installer`를 내려받을 수 있습니다. 내부 `index.html`은 기존 ESP Web Tools 기반 설치기입니다. 인터넷 연결이 필요하며 로컬 파일 실행이 제한되면 Pages 또는 localhost에서 열어야 합니다. ZIP에 들어 있는 원본 `TamaPoke-KO-OneClick-Installer.html`은 빌드용 템플릿으로, 새 펌웨어가 아직 포함되지 않습니다.

## 포함 내용과 제한

- 33종 알 / 264프레임 / 40×40 / RGB565 4bpp, 압축·복원, 균열 및 부화 연출 포함.
- 전체 소스, 알 헤더, 검증 스크립트, Actions 설정 및 설치기 템플릿 포함. 기존 세이브 구조와 레벨/진화 조건 유지. 알 표시 120px / 희귀도 테두리 132px, 좌우 이동과 방향 반전, 쓰다듬기 문구, 자동 소리 및 효과음 대기열 개선 포함.
- 기존 workflow는 PMDCollab, PokeAPI 및 검수된 기본 스프라이트 팩을 외부에서 가져옵니다. 네트워크 및 해당 외부 저장소의 접근 가능 여부에 의존합니다. 원본 BIN과 별도 개인용 Digimon SD 스프라이트 팩은 포함하지 않습니다. 기존 SD 카드는 유지하세요.
- 전체 ESP32 컴파일/실기 실행은 이 환경에서 검증하지 못했습니다. 앱 파티션(3MB) 크기 검증은 기존 Arduino 빌드에서 수행됩니다. 빌드 실패 시 첫 번째 실패 단계 및 컴파일 오류 로그를 확인하세요.
- `GITHUB_WORKFLOW_COPY.txt`는 `.github/workflows/main.yml`과 동일한 복사용 사본입니다. 두 파일은 항상 함께 수정해야 합니다.

## 최신 CI 오류 수정

- `data/digimon/types.json`을 Git에 포함하도록 수정된 `.gitignore` 유지.
- `verify_digimon_animation_evolution.py`와 `verify_home_motion_audio_v31108.py` 최신 수정본 포함.
- 통합본 재검사 결과는 `VALIDATION_FULL_v31108.txt` 참고. 이전 패치의 검증 로그도 보존했습니다.

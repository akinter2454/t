# v3.112.6 — GitHub Actions 탐험 보상 검증 수정

v3.112.5의 게임 로직, 세이브, SD 규격, 원형 화면, 훈련 터치 개선은 그대로 유지합니다. 게임 소스는 버전 문자열만 변경했습니다.

- `.github/workflows/main.yml`과 `GITHUB_WORKFLOW_COPY.txt`를 함께 수정했습니다. 기존 탐험/보물 보상 공식 `random(100) < 16 ? 8` 및 `random(100) < 8 ? XITEM_GOLD_CROWN`을 검사하던 두 grep을 실제 C++ 보상 회귀 테스트로 교체했습니다.
- `tools/verify_simple_v31123.py`: 세 지역에서 초기 보상 난수 0~99의 300개 조합을 검사하고 확정 경험치 사탕, 추가 보상 및 중복 수령 방지를 확인합니다. 오래된 grep이 되살아나면 첫 검증 단계에서 실패합니다.
- `tools/verify_ci_local.py`: 기존 Python 검사 전용 도구를 확장하여 CI의 소스 검증 단계에 있는 grep, test, 셸 조건 및 인라인 Python까지 확인합니다. 모든 run 블록의 Bash 구문도 검사합니다. 실행 환경: Linux/WSL, Python 3, PyYAML, Pillow, g++, Bash. `python3 -m pip install pyyaml pillow` 후 `python3 tools/verify_ci_local.py` 실행. 외부 생성 파일이 없을 때는 DEFER를 표시하며 전체 CI 성공으로 취급하지 않습니다.

## 적용 방법
압축을 푼 TamaPoke 폴더 내용을 기존 Git 저장소 루트에 덮어쓰세요. 특히 숨김 폴더 `.github/workflows/main.yml`이 실제로 갱신되는지 확인하고 Git에 커밋/푸시한 뒤 새 Actions 실행을 시작하세요. 이전 실패한 실행을 단순 재실행하면 이전 커밋이 사용될 수 있습니다. SD 카드 교체는 필요하지 않습니다.

## 검증 범위
외부 PMDCollab/PokeAPI 접근이 차단된 환경에서 초기 소스 검증, 동기화 전후 검사 중 로컬 실행 가능한 명령, C++ 호스트 보상 검사 및 Bash 구문을 확인했습니다. 외부 카탈로그 생성, 실제 스프라이트 패킹, ESP32 전체 컴파일 및 원격 Actions/Pages, 실기 검증은 미완료입니다. 상세 결과는 VALIDATION_v3.112.6.txt에 있습니다.

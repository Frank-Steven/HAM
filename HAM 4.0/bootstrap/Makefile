# bootstrap 工程入口（包装脚本，逻辑都在 *.sh 里）
HAMC ?= ../HAM compiler/build/hamc

.PHONY: test fixpoint regen clean

test:        ## 回归：32 项 golden + runout 对拍
	./test.sh "$(HAMC)"

fixpoint:    ## 不动点：seed 自编译 → hamc₁ → 对拍闭合
	./fixpoint.sh "$(HAMC)"

regen:       ## 编译器模块变动后重生成全部 golden/runout
	./regen.sh "$(HAMC)"

clean:       ## 清掉组装的 hamc₁ 与临时产物
	rm -rf build/hamc1 /tmp/hamc1_* /tmp/ham_boot_*.ll

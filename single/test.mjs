import assert from "node:assert/strict";
import {sortChest} from "./pack/scripts/sort.js";
class Stack {
    constructor(typeId, amount, tag, maxAmount) { Object.assign(this,{typeId,amount,tag,maxAmount}); }
    clone(){return new Stack(this.typeId,this.amount,this.tag,this.maxAmount)}
    isStackableWith(s){return this.typeId===s.typeId && this.tag===s.tag && this.maxAmount>1}
}
function box(a) {
    return {size:a.length,getItem:i=>a[i]?.clone(),setItem(i,s){a[i]=s?.clone()},
        swapItems(i,j,b){assert.equal(b,this);[a[i],a[j]]=[a[j],a[i]]}};
}
function totals(a){
    const m=new Map();
    for(const s of a) if(s){
        assert(s.amount>0 && s.amount<=s.maxAmount);
        const k=s.typeId+"/"+s.tag;
        m.set(k,(m.get(k)||0)+s.amount);
    }
    return m;
}
let seed=7;
const rnd=n=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)%n);
for(let t=0;t<1000;t++){
    const a=Array.from({length:27},()=>{
        if(!t || (t%2 && rnd(4)===0))return;
        const id=rnd(6), max=[1,16,64][id%3];
        return new Stack("item"+id,1+rnd(max),rnd(3),max);
    });
    const before=totals(a);
    sortChest(box(a));
    assert.deepEqual(totals(a),before);
    for(let i=1;i<a.length;i++)if(a[i]){
        assert(a[i-1] && a[i-1].typeId<=a[i].typeId);
        if(a[i-1].typeId===a[i].typeId)assert(a[i-1].amount>=a[i].amount);
        for(let j=0;j<i;j++)if(a[j].isStackableWith(a[i]))assert.equal(a[j].amount,a[j].maxAmount);
    }
    assert.deepEqual(sortChest(box(a)),{merges:0,swaps:0});
}
assert.throws(()=>sortChest(box(Array(54))),/27/);
const a=Array(27).fill(undefined);
a[0]=new Stack("stone",58,"",64);a[1]=new Stack("stone",20,"",64);
const b=box(a),write=b.setItem;
b.setItem=(i,s)=>{if(i===0)throw Error("test");write(i,s)};
assert.throws(()=>sortChest(b),/test/);
assert.equal(a[0].amount,58);assert.equal(a[1].amount,20);
console.log("1000 inventories, double chest rejection and rollback passed");

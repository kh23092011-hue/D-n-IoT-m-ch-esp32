// ==========================================
// 1. CẤU HÌNH FIREBASE REALTIME DATABASE
// ==========================================
const firebaseConfig = {
    databaseURL: "https://dong-dat-esp32-default-rtdb.asia-southeast1.firebasedatabase.app" // Thay tên project Firebase của bạn
};

firebase.initializeApp(firebaseConfig);
const db = firebase.database();

// ==========================================
 // 2. KHỞI TẠO MÔ HÌNH 3D TÒA NHÀ (THREE.JS)
// ==========================================
const container = document.getElementById('canvas-3d');
if (container) { 
const scene = new THREE.Scene();
scene.background = new THREE.Color(0x050811);

const camera = new THREE.PerspectiveCamera(45, container.clientWidth / container.clientHeight, 0.1, 1000);
camera.position.set(4, 4, 6);
camera.lookAt(0, 0, 0);

const renderer = new THREE.WebGLRenderer({ antialias: true });
renderer.setSize(container.clientWidth, container.clientHeight);
container.appendChild(renderer.domElement);

// Ánh sáng
const ambientLight = new THREE.AmbientLight(0xffffff, 0.6);
scene.add(ambientLight);

const dirLight = new THREE.DirectionalLight(0xffffff, 0.8);
dirLight.position.set(5, 10, 7);
scene.add(dirLight);

// Tạo Tòa nhà 3D
const geometry = new THREE.BoxGeometry(1.6, 3, 1.6);
const materials = [
    new THREE.MeshPhongMaterial({ color: 0x2563eb, transparent: true, opacity: 0.85 }),
    new THREE.MeshPhongMaterial({ color: 0x2563eb, transparent: true, opacity: 0.85 }),
    new THREE.MeshPhongMaterial({ color: 0x3b82f6 }),
    new THREE.MeshPhongMaterial({ color: 0x1d4ed8 }),
    new THREE.MeshPhongMaterial({ color: 0x2563eb, transparent: true, opacity: 0.85 }),
    new THREE.MeshPhongMaterial({ color: 0x2563eb, transparent: true, opacity: 0.85 })
];
const building = new THREE.Mesh(geometry, materials);
scene.add(building);

// Khung đế mặt đất
const grid = new THREE.GridHelper(10, 10, 0x3b82f6, 0x1e293b);
grid.position.y = -1.5;
scene.add(grid);

function animate3D() {
    requestAnimationFrame(animate3D);
    renderer.render(scene, camera);
}

animate3D();

// Tự động resize Canvas khi co giãn màn hình
window.addEventListener('resize', () => {
    if (container) {
        camera.aspect = container.clientWidth / container.clientHeight;
        camera.updateProjectionMatrix();
        renderer.setSize(container.clientWidth, container.clientHeight);
    }
}); 
} // 
// ==========================================
// 3. KHỞI TẠO BIỂU ĐỒ REALTIME (CHART.JS)
// ==========================================
const ctx = document.getElementById('quakeChart').getContext('2d');
const quakeChart = new Chart(ctx, {
    type: 'line',
    data: {
        labels: [],
        datasets: [{
            label: 'Độ lệch gia tốc ΔA (g)',
            data: [],
            borderColor: '#f59e0b',
            backgroundColor: 'rgba(245, 158, 11, 0.1)',
            fill: true,
            tension: 0.3
        }]
    },
    options: {
        responsive: true,
        maintainAspectRatio: false,
        scales: {
            x: { display: false },
            y: { min: 0, max: 0.5, grid: { color: 'rgba(255,255,255,0.05)' } }
        },
        plugins: { legend: { display: false } }
    }
});

// ==========================================
// 4. LẮNG NGHE DỮ LIỆU TỪ FIREBASE REALTIME
// ==========================================
db.ref('/SensorData').on('value', (snapshot) => {
    const data = snapshot.val();
    if (!data) return;

    // --- A. ĐỊA CHẤN MPU6050 ---
    if (data.mpu) {
        const deltaA = data.mpu.deltaA || 0;
        const tiltX = data.mpu.tiltX || 0;
        const tiltY = data.mpu.tiltY || 0;
        const isQuake = data.mpu.isEarthquake;

        document.getElementById('val-deltaA').innerHTML = `${deltaA.toFixed(3)} <small>g</small>`;
        document.getElementById('val-tiltX').innerText = `${tiltX.toFixed(1)}°`;
        document.getElementById('val-tiltY').innerText = `${tiltY.toFixed(1)}°`;

        // Xoay mô hình 3D theo độ nghiêng thực tế
        //building.rotation.z = -tiltX * (Math.PI / 180);
        //building.rotation.x = tiltY * (Math.PI / 180);

        // Cập nhật Badge
        const badgeQuake = document.getElementById('badge-quake');
        if (isQuake) {
            badgeQuake.innerText = "CẢNH BÁO ĐỊA CHẤN!";
            badgeQuake.className = "badge badge-danger";
        } else {
            badgeQuake.innerText = "BÌNH THƯỜNG";
            badgeQuake.className = "badge badge-safe";
        }

        // Cập nhật biểu đồ
        const now = new Date().toLocaleTimeString();
        quakeChart.data.labels.push(now);
        quakeChart.data.datasets[0].data.push(deltaA);
        if (quakeChart.data.labels.length > 20) {
            quakeChart.data.labels.shift();
            quakeChart.data.datasets[0].data.shift();
        }
        quakeChart.update('none');
    }

    // --- B. KHÓI / GAS MQ-2 ---
    if (data.smoke) {
        const analogVal = data.smoke.analog || 0;
        const isSmoke = data.smoke.isSmoke;

        document.getElementById('val-smoke').innerHTML = `${analogVal} <small>/ 4095</small>`;
        const percent = Math.min((analogVal / 4095) * 100, 100);
        document.getElementById('smoke-bar').style.width = `${percent}%`;

        const badgeSmoke = document.getElementById('badge-smoke');
        if (isSmoke) {
            badgeSmoke.innerText = "RÒ RỈ KHÍ GAS!";
            badgeSmoke.className = "badge badge-danger";
        } else {
            badgeSmoke.innerText = "AN TOÀN";
            badgeSmoke.className = "badge badge-safe";
        }
    }

    // --- C. LỬA HỒNG NGOẠI ---
    if (data.fire) {
        const isFire = data.fire.isFire;
        const badgeFire = document.getElementById('badge-fire');
        const valFire = document.getElementById('val-fire');

        if (isFire) {
            badgeFire.innerText = "PHÁT HIỆN LỬA!";
            badgeFire.className = "badge badge-danger";
            valFire.innerText = "NGUY HIỂM!";
            valFire.style.color = "#ef4444";
        } else {
            badgeFire.innerText = "KHÔNG CÓ LỬA";
            badgeFire.className = "badge badge-safe";
            valFire.innerText = "BÌNH THƯỜNG";
            valFire.style.color = "#f1f5f9";
        }
    }

    // --- D. TRẠNG THÁI TỔNG THỂ HỆ THỐNG ---
    if (data.system) {
        const isAlert = data.system.isAlertActive;
        const statusBadge = document.getElementById('system-status-badge');
        const statusText = document.getElementById('system-status-text');

        if (isAlert) {
            statusBadge.style.background = "rgba(239, 68, 68, 0.2)";
            statusBadge.style.borderColor = "rgba(239, 68, 68, 0.5)";
            statusBadge.style.color = "#ef4444";
            statusText.innerText = "CẢNH BÁO NGUY HIỂM!";
            
            // Đổi màu tòa nhà 3D sang đỏ khi có báo động
            //building.material.forEach(m => m.color.setHex(0xef4444));
        } else {
            statusBadge.style.background = "rgba(16, 185, 129, 0.1)";
            statusBadge.style.borderColor = "rgba(16, 185, 129, 0.3)";
            statusBadge.style.color = "#10b981";
            statusText.innerText = "HỆ THỐNG AN TOÀN";
            
            // Trả lại màu xanh mảng 3D
            //building.material.forEach(m => m.color.setHex(0x2563eb));
        }
    }
});

// Xử lý xin quyền gửi Web Push Notification
document.getElementById('btn-request-notification').addEventListener('click', () => {
    if ('Notification' in window) {
        Notification.requestPermission().then(permission => {
            if (permission === 'granted') {
                alert('Đã bật thông báo trình duyệt thành công!');
            }
        });
    }
});
